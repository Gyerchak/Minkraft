#include "protocol.hpp"

#include <poll.h>

namespace mk {
namespace {
constexpr auto poseInterval = std::chrono::milliseconds(100);
constexpr auto loginTimeout = std::chrono::seconds(10);
constexpr std::size_t maxPendingChanges = net::editLimit * 2;
}

struct Client::State {
    net::Stream stream;
    std::string hello;
    std::string message = "Connecting";
    bool connecting = false;
    bool joined = false;
    net::Clock::time_point deadline = net::Clock::now() + loginTimeout;
    net::Clock::time_point nextPose{};
    std::vector<Peer> peers;
    std::vector<Change> changes;
    std::vector<VoicePacket> voice;
    double serverSeconds = 0;
    net::Clock::time_point serverSync{};

    void fail(std::string reason) {
        stream.close();
        if (!joined) changes.clear();
        joined = false;
        voice.clear();
        connecting = false;
        peers.clear();
        message = std::move(reason);
    }

    bool handle(std::string_view line) {
        if (line.starts_with("F ")) {
            fail(std::string(line.substr(2)));
            return false;
        }
        if (line.starts_with("N ") && joined) {
            message = std::string(line.substr(2));
            return true;
        }
        if (line.starts_with("OK ") && !joined) {
            std::istringstream input{std::string(line.substr(3))};
            if (!(input >> serverSeconds) || !net::done(input) || !std::isfinite(serverSeconds) ||
                serverSeconds < 0) return false;
            serverSync = net::Clock::now();
            joined = true;
            message = "Connected";
            return true;
        }
        std::istringstream input{std::string(line)};
        char type = 0;
        input >> type;
        if (type == 'E') {
            Change change{};
            if (!net::read(input, change) || changes.size() >= maxPendingChanges) return false;
            changes.push_back(change);
            return true;
        }
        if (!joined) return false;
        if (type == 'P') {
            Peer peer{};
            if (!(input >> peer.id >> peer.name >> peer.color >> peer.x >> peer.y >> peer.z >> peer.yaw) ||
                !net::read_face(input, peer.face) || !net::token(peer.name, 24) ||
                !net::valid_pose(peer.x, peer.y, peer.z, peer.yaw)) return false;
            auto existing = std::ranges::find(peers, peer.id, &Peer::id);
            if (existing != peers.end()) *existing = std::move(peer);
            else if (peers.size() < net::playerLimit) peers.push_back(std::move(peer));
            else return false;
            return true;
        }
        if (type == 'V') {
            VoicePacket packet{};
            if (!(input >> packet.peer >> packet.gain >> packet.hex) || !net::done(input) ||
                packet.gain < 0 || packet.gain > 100 || !net::valid_voice(packet.hex)) return false;
            constexpr std::size_t queue = 256;
            if (voice.size() < queue) voice.push_back(std::move(packet));
            return true;
        }
        if (type == 'L') {
            std::uint32_t id = 0;
            if (!(input >> id) || !net::done(input)) return false;
            std::erase_if(peers, [id](const Peer& peer) { return peer.id == id; });
            return true;
        }
        return false;
    }
};

Client::Client(std::string host, int port, std::string name, std::uint32_t color,
               std::string worldKey, std::string face)
    : state_(std::make_unique<State>()) {
    auto& local = *state_;
    sockaddr_in server{};
    if (!net::address(std::move(host), port, server)) {
        local.fail("Specify a numeric IPv4 address or localhost and a port from 1 to 65535");
        return;
    }
    if (!net::token(name, 24) || !net::token(worldKey, 128)) {
        local.fail("Invalid player name or world key");
        return;
    }
    local.hello = "H " + std::to_string(net::version) + " " + name + " " +
                  std::to_string(color) + " " + worldKey;
    if (net::valid_face(face)) local.hello += " " + face;
    local.hello += '\n';
    local.stream.fd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (local.stream.fd < 0) {
        local.fail(std::strerror(errno));
        return;
    }
    net::fast_socket(local.stream.fd);
    if (connect(local.stream.fd, reinterpret_cast<sockaddr*>(&server), sizeof(server)) == 0) {
        local.stream.push(local.hello);
    } else if (errno == EINPROGRESS) {
        local.connecting = true;
    } else {
        local.fail(std::strerror(errno));
    }
}

Client::~Client() = default;

void Client::tick(double x, double y, double z, double yaw) {
    auto& local = *state_;
    if (local.stream.fd < 0) return;
    const auto now = net::Clock::now();
    if (!local.joined && now >= local.deadline) {
        local.fail("Server connection timed out");
        return;
    }
    if (local.connecting) {
        pollfd socket{local.stream.fd, POLLOUT, 0};
        const int result = poll(&socket, 1, 0);
        if (result == 0 || (result < 0 && errno == EINTR)) return;
        int error = 0;
        socklen_t errorSize = sizeof(error);
        if (result < 0 || getsockopt(local.stream.fd, SOL_SOCKET, SO_ERROR, &error, &errorSize) < 0)
            error = errno;
        if (error) {
            local.fail(std::strerror(error));
            return;
        }
        local.connecting = false;
        local.stream.push(local.hello);
    }
    if (local.joined && now >= local.nextPose && net::valid_pose(x, y, z, yaw)) {
        std::ostringstream pose;
        pose.precision(12);
        pose << "P " << x << ' ' << y << ' ' << z << ' ' << yaw << '\n';
        if (!local.stream.push(pose.str())) {
            local.fail("Server connection could not keep up");
            return;
        }
        local.nextPose = now + poseInterval;
    }
    const bool active = local.stream.flush() &&
        local.stream.pump([&local](std::string_view line) { return local.handle(line); });
    if (!active && local.stream.fd >= 0) local.fail("Disconnected from server");
}

void Client::edit(Change change) {
    if (!ready() || !net::valid(change)) return;
    if (!state_->stream.push(net::encode(change))) state_->fail("Server connection could not keep up");
}

std::vector<Change> Client::receive() {
    if (!ready() && state_->stream.fd >= 0) return {};
    return std::exchange(state_->changes, {});
}
const std::vector<Peer>& Client::peers() const { return state_->peers; }
std::string Client::status() const { return state_->message; }
bool Client::ready() const { return state_->joined; }

double Client::seconds() const {
    if (!ready()) return 0;
    return state_->serverSeconds + std::chrono::duration<double>(net::Clock::now() - state_->serverSync).count();
}

void Client::send_voice(bool global, std::string hex) {
    if (!ready() || !net::valid_voice(hex)) return;
    if (state_->stream.output.size() - state_->stream.sent > 32768) return;
    state_->stream.push(std::string(global ? "V G " : "V P ") + hex + "\n");
}

std::vector<VoicePacket> Client::receive_voice() { return std::exchange(state_->voice, {}); }
}
