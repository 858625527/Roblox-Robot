
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace SLNet {
class RakPeerInterface;
}

// A small, standard SLikeNet/RakNet client wrapper. It intentionally has no
// Roblox-specific routing, authentication, or packet transformations.
class RBXRakNet final {
public:
    enum class State {
        Offline,
        Ready,
        Connecting,
        Connected,
    };

    RBXRakNet() = default;
    ~RBXRakNet();

    RBXRakNet(const RBXRakNet&) = delete;
    RBXRakNet& operator=(const RBXRakNet&) = delete;

    bool Initialize(std::string& error);
    bool Connect(const std::string& host, std::uint16_t port, std::string& error);
    std::size_t Poll();
    void Shutdown();

    [[nodiscard]] State GetState() const noexcept;
    [[nodiscard]] bool IsRunning() const noexcept;

private:
    SLNet::RakPeerInterface* peer_ = nullptr;
    State state_ = State::Offline;
};
