#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace mk {
struct Peer {
    std::uint32_t id;
    std::string name;
    double x, y, z, yaw;
    std::uint32_t color;
    std::string face;
};

struct Change {
    int x, y, z, block;
};

struct VoicePacket {
    std::uint32_t peer;
    int gain;
    std::string hex;
};

class Client {
public:
    Client(std::string host, int port, std::string name, std::uint32_t color,
           std::string worldKey, std::string face = {});
    ~Client();
    void tick(double x, double y, double z, double yaw);
    void edit(Change change);
    std::vector<Change> receive();
    const std::vector<Peer>& peers() const;
    std::string status() const;
    bool ready() const;
    double seconds() const;
    void send_voice(bool global, std::string hex);
    std::vector<VoicePacket> receive_voice();

private:
    struct State;
    std::unique_ptr<State> state_;
};
}
