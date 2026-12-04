#include "RBXRakNet.h"

#include <iostream>

#include <MessageIdentifiers.h>
#include <RakPeerInterface.h>

namespace {

const char* DescribePacket(unsigned char messageId) {
    switch (messageId) {
    case ID_CONNECTION_REQUEST_ACCEPTED:
        return "ID_CONNECTION_REQUEST_ACCEPTED";
    case ID_CONNECTION_ATTEMPT_FAILED:
        return "ID_CONNECTION_ATTEMPT_FAILED";
    case ID_NO_FREE_INCOMING_CONNECTIONS:
        return "ID_NO_FREE_INCOMING_CONNECTIONS";
    case ID_DISCONNECTION_NOTIFICATION:
        return "ID_DISCONNECTION_NOTIFICATION";
    case ID_CONNECTION_LOST:
        return "ID_CONNECTION_LOST";
    case ID_ALREADY_CONNECTED:
        return "ID_ALREADY_CONNECTED";
    case ID_CONNECTION_BANNED:
        return "ID_CONNECTION_BANNED";
    case ID_INVALID_PASSWORD:
        return "ID_INVALID_PASSWORD";
    case ID_INCOMPATIBLE_PROTOCOL_VERSION:
        return "ID_INCOMPATIBLE_PROTOCOL_VERSION";
    default:
        return "application or unhandled RakNet message";
    }
}

} // namespace

RBXRakNet::~RBXRakNet() {
    Shutdown();
}

bool RBXRakNet::Initialize(std::string& error) {
    error.clear();

    if (peer_ != nullptr && state_ != State::Offline) {
        return true;
    }
    if (peer_ != nullptr) {
        Shutdown();
    }

    peer_ = SLNet::RakPeerInterface::GetInstance();
    if (peer_ == nullptr) {
        error = "RakPeerInterface::GetInstance returned null";
        return false;
    }

    SLNet::SocketDescriptor socketDescriptor(0, nullptr);
    const auto result = peer_->Startup(1, &socketDescriptor, 1);
    if (result != SLNet::RAKNET_STARTED) {
        error = "RakPeerInterface::Startup failed (code "
            + std::to_string(static_cast<int>(result)) + ")";
        SLNet::RakPeerInterface::DestroyInstance(peer_);
        peer_ = nullptr;
        return false;
    }

    state_ = State::Ready;
    return true;
}

bool RBXRakNet::Connect(const std::string& host, std::uint16_t port, std::string& error) {
    error.clear();

    if (peer_ == nullptr || state_ == State::Offline) {
        error = "Initialize must succeed before Connect";
        return false;
    }
    if (host.empty()) {
        error = "host must not be empty";
        return false;
    }
    if (port == 0) {
        error = "port must be in the range 1-65535";
        return false;
    }
    if (state_ == State::Connecting || state_ == State::Connected) {
        error = "a connection is already active";
        return false;
    }

    const auto result = peer_->Connect(host.c_str(), port, nullptr, 0);
    if (result != SLNet::CONNECTION_ATTEMPT_STARTED) {
        error = "RakPeerInterface::Connect could not start (code "
            + std::to_string(static_cast<int>(result)) + ")";
        return false;
    }

    state_ = State::Connecting;
    return true;
}

std::size_t RBXRakNet::Poll() {
    if (peer_ == nullptr) {
        return 0;
    }

    std::size_t packetCount = 0;
    for (SLNet::Packet* packet = peer_->Receive(); packet != nullptr;
         peer_->DeallocatePacket(packet), packet = peer_->Receive()) {
        ++packetCount;

        const unsigned char messageId = packet->length == 0 ? 0 : packet->data[0];
        char source[128]{};
        packet->systemAddress.ToString(true, source, sizeof(source));

        std::cout << "RakNet packet from " << source
                  << ": id=" << static_cast<unsigned int>(messageId)
                  << ", bytes=" << packet->length
                  << " (" << DescribePacket(messageId) << ")\n";

        switch (messageId) {
        case ID_CONNECTION_REQUEST_ACCEPTED:
        case ID_ALREADY_CONNECTED:
            state_ = State::Connected;
            break;

        case ID_CONNECTION_ATTEMPT_FAILED:
        case ID_NO_FREE_INCOMING_CONNECTIONS:
        case ID_DISCONNECTION_NOTIFICATION:
        case ID_CONNECTION_LOST:
        case ID_CONNECTION_BANNED:
        case ID_INVALID_PASSWORD:
        case ID_INCOMPATIBLE_PROTOCOL_VERSION:
            state_ = State::Ready;
            break;

        default:
            break;
        }
    }

    return packetCount;
}

void RBXRakNet::Shutdown() {
    if (peer_ == nullptr) {
        state_ = State::Offline;
        return;
    }

    peer_->Shutdown(300);
    SLNet::RakPeerInterface::DestroyInstance(peer_);
    peer_ = nullptr;
    state_ = State::Offline;
}

RBXRakNet::State RBXRakNet::GetState() const noexcept {
    return state_;
}

bool RBXRakNet::IsRunning() const noexcept {
    return state_ == State::Connecting || state_ == State::Connected;
}
