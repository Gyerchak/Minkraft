#pragma once

#include <memory>
#include <string>

namespace mk {
class Client;

class Voice {
public:
    Voice();
    ~Voice();
    void tick(Client& client, bool pushToTalk, bool global, bool enabled);
    std::string status() const;

private:
    struct State;
    std::unique_ptr<State> state_;
};
}
