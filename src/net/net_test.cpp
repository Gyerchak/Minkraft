#include "net.hpp"
#include "voice.hpp"
#include <SDL3/SDL.h>
#include <opus.h>

#include <algorithm>
#include <arpa/inet.h>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <signal.h>
#include <stdexcept>
#include <sys/socket.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

namespace {
using namespace std::chrono_literals;

void require(bool condition, const char *message) {
    if (!condition)
        throw std::runtime_error(message);
}

int test_port() {
    const int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    require(fd >= 0, "Test socket failed");
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t size = sizeof(address);
    const bool success = bind(fd, reinterpret_cast<sockaddr *>(&address), size) == 0 &&
                         getsockname(fd, reinterpret_cast<sockaddr *>(&address), &size) == 0;
    close(fd);
    require(success, "Could not select an available loopback port");
    return ntohs(address.sin_port);
}

class Server {
  public:
    Server(const char *executable, int port, const std::string &directory) {
        const std::string number = std::to_string(port);
        const std::string save = directory + "/world.journal";
        const std::string plugin = directory + "/rules.plugin";
        child_ = fork();
        require(child_ >= 0, "Server fork failed");
        if (child_ == 0) {
            execl(executable, executable, "--port", number.c_str(), "--save", save.c_str(), "--world",
                  "test-world", "--plugin", plugin.c_str(), static_cast<char *>(nullptr));
            _exit(127);
        }
        // Cold starts on a busy machine can exceed any fixed delay. Wait for
        // the actual listener before constructing our non-retrying clients.
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        address.sin_port = htons(port);
        for (int i = 0; i < 500; ++i) {
            if (waitpid(child_, nullptr, WNOHANG) == child_)
                throw std::runtime_error("Server exited before opening its listener");
            int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
            if (fd >= 0) {
                bool connected = connect(fd, reinterpret_cast<sockaddr *>(&address), sizeof(address)) == 0;
                close(fd);
                if (connected)
                    return;
            }
            std::this_thread::sleep_for(10ms);
        }
        kill(child_, SIGTERM);
        waitpid(child_, nullptr, 0);
        throw std::runtime_error("Timed out waiting for the server listener");
    }

    Server(const Server &) = delete;
    Server &operator=(const Server &) = delete;
    ~Server() {
        kill(child_, SIGTERM);
        waitpid(child_, nullptr, 0);
    }

  private:
    pid_t child_ = -1;
};

bool contains(const std::vector<mk::Change> &changes, mk::Change expected) {
    return std::ranges::any_of(changes, [expected](mk::Change found) {
        return found.x == expected.x && found.y == expected.y && found.z == expected.z &&
               found.block == expected.block;
    });
}

void run(const char *executable, const std::string &directory) {
    const int port = test_port();
    {
        std::ofstream plugin(directory + "/rules.plugin");
        plugin << "protect -2 0 -2 2 10 2\n"
                  "replace 12 13\n"
                  "deny 31\n"
                  "operator Alex\n"
                  "welcome Test village\n";
        require(static_cast<bool>(plugin), "Could not create plugin fixture");
    }
    {
        Server server(executable, port, directory);
        const std::string face = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
        mk::Client alex("localhost", port, "Alex", 0xffcc00ff, "test-world", std::string(64, 'F'));
        mk::Client robin("127.0.0.1", port, "Robin", 0xffab1932, "test-world", face);
        mk::Client mismatch("127.0.0.1", port, "Mismatch", 0xffffffff, "other-world");
        auto step = [&](int robinX = 64) {
            alex.tick(0, 5, 0, 40);
            robin.tick(robinX, 6, 0, 0);
            mismatch.tick(0, 5, 0, 0);
            std::this_thread::sleep_for(10ms);
        };
        auto wait_for = [&](auto predicate, const char *failure, int robinX = 64) {
            for (int attempt = 0; attempt < 200; ++attempt) {
                step(robinX);
                if (predicate())
                    return;
            }
            throw std::runtime_error(std::string(failure) + " (Alex: " + alex.status() +
                                     ", Robin: " + robin.status() + ", mismatch: " + mismatch.status() + ")");
        };

        wait_for(
            [&] {
                return alex.ready() && robin.ready() && alex.peers().size() == 1 &&
                       robin.peers().size() == 1 && mismatch.status().starts_with("World key");
            },
            "Join, presence, or world verification failed");
        require(alex.status() == "Test village", "Welcome rule was not applied");
        require(alex.peers().front().color == 0xffab1932, "Skin color was not relayed");
        require(alex.peers().front().face == face, "Custom face was not relayed");
        require(robin.peers().front().face.empty(), "Invalid face did not fall back to default");
        require(alex.seconds() > 0 && std::abs(alex.seconds() - robin.seconds()) < 0.1,
                "Server time did not match");

        robin.edit({0, 5, 0, 11});
        wait_for([&] { return robin.status().find("protected") != std::string::npos; },
                 "Protected region accepted edit");
        require(alex.receive().empty() && robin.receive().empty(), "Rejected edit leaked");

        robin.edit({70, 5, 0, 31});
        wait_for([&] { return robin.status().find("server rules") != std::string::npos; },
                 "Block deny rule ignored");
        require(alex.receive().empty() && robin.receive().empty(), "Denied block edit leaked");

        alex.edit({0, 5, 0, 11});
        robin.edit({64, 5, 0, 12});
        std::vector<mk::Change> alexEdits;
        std::vector<mk::Change> robinEdits;
        wait_for(
            [&] {
                auto a = alex.receive();
                auto r = robin.receive();
                alexEdits.insert(alexEdits.end(), a.begin(), a.end());
                robinEdits.insert(robinEdits.end(), r.begin(), r.end());
                return alexEdits.size() >= 2 && robinEdits.size() >= 2;
            },
            "Edits did not reach both clients");
        for (const auto *edits : {&alexEdits, &robinEdits}) {
            require(contains(*edits, {0, 5, 0, 11}), "Local operator could not place torch");
            require(contains(*edits, {64, 5, 0, 13}), "Replacement edit did not match on both clients");
        }

        alex.send_voice(false, "00");
        alex.send_voice(true, "11");
        bool heard = false;
        wait_for(
            [&] {
                for (const auto &packet : robin.receive_voice()) {
                    require(packet.hex == "11" && packet.gain == 100, "Proximity voice crossed its range");
                    heard = true;
                }
                return heard;
            },
            "Global voice was not relayed");
        for (int i = 0; i < 20; ++i)
            step(8);
        alex.send_voice(false, "22");
        wait_for(
            [&] {
                const auto heardNearby = robin.receive_voice();
                if (heardNearby.empty())
                    return false;
                require(heardNearby.front().hex == "22" && heardNearby.front().gain > 0 &&
                            heardNearby.front().gain < 100,
                        "Nearby voice was not attenuated");
                return true;
            },
            "Nearby voice was not relayed", 8);
        // Only a dummy SDL recording device is allowed in this test.
        require(SDL_SetHintWithPriority(SDL_HINT_AUDIO_DRIVER, "dummy", SDL_HINT_OVERRIDE),
                "Dummy audio driver could not be selected");
        mk::Voice voice;
        voice.tick(alex, false, false, true);
        require(SDL_GetCurrentAudioDriver() && std::string(SDL_GetCurrentAudioDriver()) == "dummy",
                "Refusing to test capture without dummy audio");
        require(voice.status() == "Voice ready", "Dummy playback unavailable");
        wait_for(
            [&] {
                voice.tick(alex, true, false, true);
                for (auto &packet : robin.receive_voice()) {
                    std::vector<unsigned char> data;
                    for (size_t n = 0; n < packet.hex.size(); n += 2)
                        data.push_back(std::stoi(packet.hex.substr(n, 2), nullptr, 16));
                    if (opus_packet_get_nb_samples(data.data(), data.size(), 16000) == 320 && packet.gain > 0)
                        return true;
                }
                return false;
            },
            "Dummy input did not produce an Opus frame", 8);
        voice.tick(alex, false, false, true);
        require(voice.status() == "Voice ready", "Push-to-talk release failed");
        voice.tick(alex, false, false, false);
        require(voice.status() == "Voice off", "Voice disable failed");
        std::cout << "Dummy input and Opus relay passed\n";
    }
    {
        Server server(executable, port, directory);
        mk::Client client("localhost", port, "LateJoin", 0, "test-world");
        for (int i = 0; i < 200 && !client.ready(); ++i) {
            client.tick(0, 5, 0, 0);
            std::this_thread::sleep_for(10ms);
        }
        require(client.ready(), "Could not join restarted server");
        const auto snapshot = client.receive();
        require(snapshot.size() == 2 && contains(snapshot, {0, 5, 0, 11}) &&
                    contains(snapshot, {64, 5, 0, 13}),
                "Restart lost or misapplied world edits");
    }
    mk::Client invalidAddress("127.0.0.1", 65536, "LateJoin", 0, "test-world");
    require(!invalidAddress.ready() && invalidAddress.status().find("IPv4") != std::string::npos,
            "Invalid port was not rejected");
    mk::Client unavailable("127.0.0.1", port, "LateJoin", 0, "test-world");
    unavailable.tick(0, 5, 0, 0);
    require(!unavailable.ready() && unavailable.status() != "Connecting",
            "Failed connection did not surface");
}
} // namespace

int main(int argc, char **argv) {
    try {
        require(argc == 3, "Usage: minkraft-net-test SERVER BUILD_DIRECTORY");
        std::string path = std::string(argv[2]) + "/net-test-XXXXXX";
        require(mkdtemp(path.data()) != nullptr, "Could not create test fixture directory");
        run(argv[1], path);
        std::cout << "Multiplayer integration passed\n";
    } catch (const std::exception &error) {
        std::cerr << "Multiplayer integration failed: " << error.what() << '\n';
        return 1;
    }
}
