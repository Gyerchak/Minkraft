#include "protocol.hpp"

#include <charconv>
#include <csignal>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <map>
#include <stdexcept>
#include <thread>
#include <tuple>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>

namespace {
using namespace mk;
using namespace mk::net;
using Coordinate = std::tuple<int, int, int>;
constexpr auto cycle = std::chrono::milliseconds(20);
constexpr auto loginTimeout = std::chrono::seconds(5);
constexpr auto idleTimeout = std::chrono::seconds(90);
constexpr std::size_t journalLimit = 64 * 1024 * 1024;
volatile std::sig_atomic_t running = 1;

void stop(int) { running = 0; }

struct Area {
    int x1, y1, z1, x2, y2, z2;

    bool contains(Change change) const {
        return change.x >= x1 && change.x <= x2 && change.y >= y1 && change.y <= y2 &&
               change.z >= z1 && change.z <= z2;
    }
};

struct Plugins {
    std::vector<Area> areas;
    std::map<int, int> replacements;
    std::vector<std::string> operators;
    std::string welcome;

    void load(const std::string& path) {
        std::ifstream config(path);
        if (!config) throw std::runtime_error("Cannot open plugin file " + path);
        std::string line;
        for (int lineNumber = 1; std::getline(config, line); ++lineNumber) {
            if (lineNumber > 1024 || line.size() > lineLimit)
                throw std::runtime_error("Plugin file exceeds line limits " + path);
            std::istringstream input(line);
            std::string directive;
            if (!(input >> directive) || directive.starts_with('#')) continue;
            if (directive == "protect") {
                Area area{};
                if (input >> area.x1 >> area.y1 >> area.z1 >> area.x2 >> area.y2 >> area.z2 &&
                    done(input) && valid({area.x1, area.y1, area.z1, 0}) &&
                    valid({area.x2, area.y2, area.z2, 0}) &&
                    area.x1 <= area.x2 && area.y1 <= area.y2 && area.z1 <= area.z2) {
                    areas.push_back(area);
                    continue;
                }
            } else if (directive == "replace") {
                int from = 0, to = 0;
                if (input >> from >> to && done(input) && from >= 1 && from <= 31 && to >= 0 && to <= 31) {
                    replacements.insert_or_assign(from, to);
                    continue;
                }
            } else if (directive == "deny") {
                int block = 0;
                if (input >> block && done(input) && block >= 0 && block <= 31) {
                    replacements.insert_or_assign(block, -1);
                    continue;
                }
            } else if (directive == "operator") {
                std::string name;
                if (input >> name && done(input) && token(name, 24)) {
                    operators.push_back(std::move(name));
                    continue;
                }
            } else if (directive == "welcome") {
                std::string message;
                std::getline(input >> std::ws, message);
                if (std::ranges::all_of(message, [](unsigned char ch) { return ch >= 32 && ch != 127; })) {
                    welcome = std::move(message);
                    continue;
                }
            }
            throw std::runtime_error("Invalid plugin directive in " + path + ":" + std::to_string(lineNumber));
        }
        if (!config.eof()) throw std::runtime_error("Cannot read plugin file " + path);
    }
};

struct Options {
    std::string bind = "127.0.0.1";
    int port = 27470;
    std::string world;
    std::string save;
    Plugins plugins;
};

Options arguments(int argc, char** argv) {
    Options options;
    for (int i = 1; i < argc; ++i) {
        std::string_view flag = argv[i];
        if (++i == argc) throw std::runtime_error("Missing value for " + std::string(flag));
        std::string value = argv[i];
        if (flag == "--bind") options.bind = std::move(value);
        else if (flag == "--port") {
            const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), options.port);
            if (error != std::errc{} || end != value.data() + value.size())
                throw std::runtime_error("Invalid port");
        } else if (flag == "--world") {
            if (!token(value, 128)) throw std::runtime_error("Invalid world key");
            options.world = std::move(value);
        } else if (flag == "--save") {
            options.save = std::move(value);
        } else if (flag == "--plugin") {
            options.plugins.load(value);
        } else {
            throw std::runtime_error("Unknown flag " + std::string(flag));
        }
    }
    return options;
}

struct Journal {
    struct CloseFile {
        void operator()(std::FILE* handle) const { std::fclose(handle); }
    };
    std::unique_ptr<std::FILE, CloseFile> file;
    std::map<Coordinate, int> changes;
    std::string world;
    std::size_t written = 0;
    bool broken = false;

    Journal(const std::string& path, std::string worldKey) : world(std::move(worldKey)) {
        if (path.empty()) return;
        const int fd = open(path.c_str(), O_CREAT | O_RDWR | O_APPEND | O_CLOEXEC, 0600);
        if (fd < 0) throw std::runtime_error("Cannot open journal " + path);
        file.reset(fdopen(fd, "a+"));
        if (!file) {
            ::close(fd);
            throw std::runtime_error("Cannot open journal stream " + path);
        }
        if (flock(fd, LOCK_EX | LOCK_NB) < 0)
            throw std::runtime_error("Cannot lock journal " + path);
        struct stat info{};
        if (fstat(fd, &info) < 0 || !S_ISREG(info.st_mode) || info.st_size < 0 ||
            static_cast<std::uintmax_t>(info.st_size) > journalLimit)
            throw std::runtime_error("Invalid or oversized journal " + path);
        written = static_cast<std::size_t>(info.st_size);
        if (written == 0) {
            if (!world.empty() && !append("MK1 " + world + "\n"))
                throw std::runtime_error("Cannot initialize journal " + path);
            return;
        }
        char buffer[lineLimit + 2];
        if (!std::fgets(buffer, sizeof(buffer), file.get())) throw std::runtime_error("Unreadable journal " + path);
        std::string header(buffer);
        if (!header.starts_with("MK1 ") || !header.ends_with('\n') ||
            !token(std::string_view(header).substr(4, header.size() - 5), 128))
            throw std::runtime_error("Invalid journal header " + path);
        const auto savedWorld = header.substr(4, header.size() - 5);
        if (!claim(savedWorld)) throw std::runtime_error("Journal world differs from --world");
        while (std::fgets(buffer, sizeof(buffer), file.get())) {
            std::string record(buffer);
            if (!record.starts_with("E ") || !record.ends_with('\n'))
                throw std::runtime_error("Invalid journal record " + path);
            std::istringstream input(record.substr(2));
            Change change{};
            if (!read(input, change)) throw std::runtime_error("Invalid edit in journal " + path);
            changes.insert_or_assign({change.x, change.y, change.z}, change.block);
            if (changes.size() > editLimit) throw std::runtime_error("Too many coordinates in journal " + path);
        }
        if (std::ferror(file.get()) || std::ftell(file.get()) != info.st_size)
            throw std::runtime_error("Journal read failed " + path);
    }

    bool append(const std::string& record) {
        if (!file) return true;
        if (broken || written + record.size() > journalLimit) return false;
        if (std::fwrite(record.data(), 1, record.size(), file.get()) != record.size() ||
            std::fflush(file.get()) != 0 || fdatasync(fileno(file.get())) != 0) {
            broken = true;
            return false;
        }
        written += record.size();
        return true;
    }

    bool claim(const std::string& key) {
        if (!world.empty()) return world == key;
        if (written == 0 && !append("MK1 " + key + "\n")) return false;
        world = key;
        return true;
    }

    bool store(Change change, const std::string& record) {
        const Coordinate coordinate{change.x, change.y, change.z};
        auto existing = changes.find(coordinate);
        if (existing != changes.end() && existing->second == change.block) return true;
        if (existing == changes.end() && changes.size() >= editLimit) return false;
        if (!append(record)) return false;
        changes.insert_or_assign(coordinate, change.block);
        return true;
    }
};

struct Session {
    Stream stream;
    Peer peer{};
    Clock::time_point lastMessage = Clock::now();
    Clock::time_point rateStart = lastMessage;
    Clock::time_point closeAt{};
    bool local = false;
    bool joined = false;
    bool posed = false;
    int messages = 0;
    int edits = 0;
    int voiceFrames = 0;
};

bool lan_source(std::uint32_t ip) {
    return ip >> 24 == 10 || ip >> 24 == 127 || ip >> 16 == 0xc0a8 ||
           ip >> 20 == 0xac1 || ip >> 16 == 0xa9fe;
}

std::string pose(const Peer& peer) {
    std::ostringstream data;
    data.precision(12);
    data << "P " << peer.id << ' ' << peer.name << ' ' << peer.color << ' ' << peer.x << ' '
         << peer.y << ' ' << peer.z << ' ' << peer.yaw;
    if (!peer.face.empty()) data << ' ' << peer.face;
    data << '\n';
    return data.str();
}

class Server {
public:
    explicit Server(Options options) : options_(std::move(options)), journal_(options_.save, options_.world) {}

    void run() {
        sockaddr_in bound{};
        if (!address(options_.bind, options_.port, bound) ||
            (bound.sin_addr.s_addr != INADDR_ANY && !lan_source(ntohl(bound.sin_addr.s_addr))))
            throw std::runtime_error("Specify a private IPv4 bind address, loopback or 0.0.0.0 and a valid port");
        Stream listener(socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0));
        int yes = 1;
        if (listener.fd < 0 ||
            setsockopt(listener.fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes)) < 0 ||
            bind(listener.fd, reinterpret_cast<sockaddr*>(&bound), sizeof(bound)) < 0 ||
            listen(listener.fd, static_cast<int>(playerLimit)) < 0)
            throw std::runtime_error(std::strerror(errno));
        std::cout << "Minkraft listening on " << options_.bind << ':' << options_.port << std::endl;
        while (running) {
            accept_clients(listener.fd);
            for (const auto& client : clients_) tick(*client);
            std::vector<std::uint32_t> departures;
            std::erase_if(clients_, [&departures](const auto& client) {
                if (client->stream.fd >= 0) return false;
                if (client->joined) departures.push_back(client->peer.id);
                return true;
            });
            for (const auto id : departures)
                for (const auto& client : clients_)
                    if (client->joined) send_to(*client, "L " + std::to_string(id) + "\n");
            std::this_thread::sleep_for(cycle);
        }
    }

private:
    Options options_;
    Journal journal_;
    std::vector<std::unique_ptr<Session>> clients_;
    std::uint32_t nextId_ = 1;
    const Clock::time_point started_ = Clock::now();

    void accept_clients(int listener) {
        for (std::size_t attempts = 0; attempts < playerLimit; ++attempts) {
            sockaddr_in source{};
            socklen_t size = sizeof(source);
            const int fd = accept4(listener, reinterpret_cast<sockaddr*>(&source), &size,
                                   SOCK_NONBLOCK | SOCK_CLOEXEC);
            if (fd < 0) return;
            const auto ip = ntohl(source.sin_addr.s_addr);
            if (clients_.size() >= playerLimit || !lan_source(ip)) {
                constexpr std::string_view reject = "F Server unavailable\n";
                send(fd, reject.data(), reject.size(), MSG_NOSIGNAL);
                ::close(fd);
                continue;
            }
            auto client = std::make_unique<Session>();
            client->stream.fd = fd;
            fast_socket(fd);
            client->local = ip >> 24 == 127;
            clients_.push_back(std::move(client));
        }
    }

    static void send_to(Session& client, std::string_view message) {
        if (client.stream.fd >= 0 && !client.stream.push(message)) client.stream.close();
    }

    void broadcast(std::string_view message, const Session& except) {
        for (const auto& client : clients_)
            if (client.get() != &except && client->joined) send_to(*client, message);
    }

    static bool reject(Session& client, std::string message) {
        send_to(client, "F " + message + "\n");
        client.closeAt = Clock::now() + std::chrono::seconds(1);
        return true;
    }

    double seconds() const { return std::chrono::duration<double>(Clock::now() - started_).count(); }

    bool join(Session& client, char type, std::istringstream& input) {
        std::string world;
        unsigned clientVersion = 0;
        if (type != 'H' || !(input >> clientVersion >> client.peer.name >> client.peer.color >> world) ||
            clientVersion != version || !token(client.peer.name, 24) || !token(world, 128) ||
            !read_face(input, client.peer.face))
            return reject(client, "Incompatible client or invalid login");
        if (std::ranges::any_of(clients_, [&client](const auto& other) {
                return other->joined && other->peer.name == client.peer.name;
            }))
            return reject(client, "Player name is already in use");
        if (!journal_.claim(world)) return reject(client, "World key differs from the server or journal is unavailable");
        for (const auto& [coord, block] : journal_.changes) {
            const auto [x, y, z] = coord;
            send_to(client, encode({x, y, z, block}));
        }
        client.peer.id = nextId_++;
        client.joined = true;
        send_to(client, "OK " + std::to_string(seconds()) + "\n");
        if (!options_.plugins.welcome.empty()) send_to(client, "N " + options_.plugins.welcome + "\n");
        for (const auto& other : clients_)
            if (other.get() != &client && other->joined && other->posed) send_to(client, pose(other->peer));
        return true;
    }

    bool edit(Session& client, std::istringstream& input) {
        Change change{};
        if (!read(input, change)) return false;
        if (++client.edits > 25) return true;
        const auto& plugins = options_.plugins;
        const bool operatorOnHost = client.local &&
            std::ranges::find(plugins.operators, client.peer.name) != plugins.operators.end();
        if (!operatorOnHost && std::ranges::any_of(plugins.areas, [change](const Area& area) {
                return area.contains(change);
            })) {
            send_to(client, "N Edit rejected in protected area\n");
            return true;
        }
        const auto replacement = plugins.replacements.find(change.block);
        if (replacement != plugins.replacements.end()) {
            if (replacement->second < 0) {
                send_to(client, "N Block edit rejected by server rules\n");
                return true;
            }
            change.block = replacement->second;
        }
        const std::string record = encode(change);
        if (!journal_.store(change, record)) {
            send_to(client, "N Server edit storage unavailable or full\n");
            return true;
        }
        send_to(client, record);
        broadcast(record, client);
        return true;
    }

    bool voice(Session& client, std::istringstream& input) {
        char mode = 0;
        std::string packet;
        if (!(input >> mode >> packet) || !done(input) || (mode != 'G' && mode != 'P') ||
            !valid_voice(packet)) return false;
        if (++client.voiceFrames > 60 || !client.posed) return true;
        for (const auto& listener : clients_) {
            if (listener.get() == &client || !listener->joined || !listener->posed ||
                listener->stream.output.size() - listener->stream.sent > 32768) continue;
            const double distance = std::hypot(client.peer.x - listener->peer.x, client.peer.y - listener->peer.y,
                                               client.peer.z - listener->peer.z);
            constexpr double range = 32;
            if (mode == 'P' && distance >= range) continue;
            const int gain = mode == 'G' ? 100 : std::clamp(static_cast<int>(100 * (1 - distance / range)), 0, 100);
            send_to(*listener, "V " + std::to_string(client.peer.id) + " " + std::to_string(gain) + " " + packet + "\n");
        }
        return true;
    }

    bool handle(Session& client, std::string_view line) {
        if (client.closeAt != Clock::time_point{}) return true;
        client.lastMessage = Clock::now();
        if (client.lastMessage - client.rateStart >= std::chrono::seconds(1)) {
            client.rateStart = client.lastMessage;
            client.messages = client.edits = client.voiceFrames = 0;
        }
        if (++client.messages > 120) return false;
        std::istringstream input{std::string(line)};
        char type = 0;
        input >> type;
        if (!client.joined) return join(client, type, input);
        if (type == 'E') return edit(client, input);
        if (type == 'V') return voice(client, input);
        if (type == 'P') {
            auto& peer = client.peer;
            if (!(input >> peer.x >> peer.y >> peer.z >> peer.yaw) || !done(input) ||
                !valid_pose(peer.x, peer.y, peer.z, peer.yaw)) return false;
            client.posed = true;
            broadcast(pose(peer), client);
            return true;
        }
        return false;
    }

    void tick(Session& client) {
        if (client.stream.fd < 0) return;
        const auto now = Clock::now();
        if (client.closeAt != Clock::time_point{}) {
            if (!client.stream.flush() || now >= client.closeAt || client.stream.sent == client.stream.output.size())
                client.stream.close();
            return;
        }
        if (now - client.lastMessage > (client.joined ? idleTimeout : loginTimeout) ||
            !client.stream.pump([this, &client](std::string_view line) { return handle(client, line); }) ||
            !client.stream.flush())
            client.stream.close();
    }
};
}

int main(int argc, char** argv) {
    try {
        if (argc == 2 && std::string_view(argv[1]) == "--help") {
            std::cout << "Usage: minkraft-server [--bind IP] [--port PORT] [--world KEY] [--save FILE]"
                         " [--plugin FILE]...\n";
            return 0;
        }
        std::signal(SIGINT, stop);
        std::signal(SIGTERM, stop);
        Server(arguments(argc, argv)).run();
    } catch (const std::exception& error) {
        std::cerr << "Minkraft server: " << error.what() << '\n';
        return 1;
    }
}
