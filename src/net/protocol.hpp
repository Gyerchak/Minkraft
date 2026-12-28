#pragma once

#include "net.hpp"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <netinet/tcp.h>
#include <unistd.h>

namespace mk::net {
using Clock = std::chrono::steady_clock;
constexpr int horizontalLimit = 1000000000;
constexpr unsigned version = 2;
constexpr std::size_t lineLimit = 512;
constexpr std::size_t queueLimit = 4 * 1024 * 1024;
constexpr std::size_t editLimit = 65536;
constexpr std::size_t playerLimit = 16;

inline bool address(std::string host, int port, sockaddr_in& result) {
    if (host == "localhost") host = "127.0.0.1";
    result.sin_family = AF_INET;
    result.sin_port = htons(static_cast<std::uint16_t>(port));
    return port > 0 && port <= 65535 && inet_pton(AF_INET, host.c_str(), &result.sin_addr) == 1;
}

inline bool token(std::string_view input, std::size_t max) {
    return !input.empty() && input.size() <= max &&
           std::ranges::all_of(input, [](unsigned char ch) { return ch >= 33 && ch <= 126; });
}

inline void fast_socket(int fd) {
    const int yes = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &yes, sizeof(yes));
}

inline bool lowercase_hex(std::string_view input) {
    return std::ranges::all_of(input, [](char ch) {
        return (ch >= 'a' && ch <= 'f') || (ch >= '0' && ch <= '9');
    });
}

inline bool valid_voice(std::string_view packet) {
    return !packet.empty() && packet.size() <= 400 && packet.size() % 2 == 0 &&
           lowercase_hex(packet);
}

inline bool valid_face(std::string_view face) {
    return face.size() == 64 && lowercase_hex(face);
}

inline bool valid(Change change) {
    return change.x >= -horizontalLimit && change.x <= horizontalLimit &&
           change.z >= -horizontalLimit && change.z <= horizontalLimit &&
           change.y >= -1299 && change.y <= 9000 && change.block >= 0 && change.block <= 31;
}

inline bool valid_pose(double x, double y, double z, double yaw) {
    return std::abs(x) <= horizontalLimit && y >= -1310 && y <= 9100 &&
           std::abs(z) <= horizontalLimit && std::abs(yaw) <= 100000;
}

inline bool done(std::istringstream& input) {
    input >> std::ws;
    return input.eof();
}

inline bool read_face(std::istringstream& input, std::string& face) {
    face.clear();
    if (done(input)) return true;
    if (!(input >> face) || !done(input)) return false;
    if (!valid_face(face)) face.clear();
    return true;
}

inline bool read(std::istringstream& input, Change& change) {
    return (input >> change.x >> change.y >> change.z >> change.block) &&
           done(input) && valid(change);
}

inline std::string encode(Change change) {
    return "E " + std::to_string(change.x) + " " + std::to_string(change.y) + " " +
           std::to_string(change.z) + " " + std::to_string(change.block) + "\n";
}

struct Stream {
    int fd = -1;
    std::string input;
    std::string output;
    std::size_t sent = 0;

    Stream() = default;
    explicit Stream(int socket) : fd(socket) {}
    Stream(const Stream&) = delete;
    Stream& operator=(const Stream&) = delete;
    ~Stream() { close(); }

    void close() {
        if (fd >= 0) ::close(std::exchange(fd, -1));
    }

    bool push(std::string_view message) {
        if (output.size() - sent + message.size() > queueLimit) return false;
        if (sent && (sent == output.size() || sent >= 65536)) {
            output.erase(0, sent);
            sent = 0;
        }
        output.append(message);
        return true;
    }

    bool flush() {
        if (sent == output.size()) return true;
        const auto count = send(fd, output.data() + sent, output.size() - sent, MSG_NOSIGNAL);
        if (count < 0) return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
        sent += static_cast<std::size_t>(count);
        return true;
    }

    template<class Handle>
    bool pump(Handle handle) {
        char buffer[16384];
        for (int attempt = 0; attempt < 4; ++attempt) {
            const auto count = recv(fd, buffer, sizeof(buffer), 0);
            if (count == 0) return false;
            if (count < 0) return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
            input.append(buffer, static_cast<std::size_t>(count));
            std::size_t start = 0;
            while (true) {
                const auto end = input.find('\n', start);
                if (end == std::string::npos) break;
                if (end - start > lineLimit || !handle(std::string_view(input).substr(start, end - start)))
                    return false;
                start = end + 1;
            }
            input.erase(0, start);
            if (input.size() > lineLimit) return false;
        }
        return true;
    }
};
}
