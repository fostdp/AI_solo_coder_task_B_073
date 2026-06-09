#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <thread>
#include <atomic>
#include <array>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#endif

class UdpReceiver {
public:
    using Callback = std::function<void(const uint8_t*, size_t, const std::string&)>;

    explicit UdpReceiver(int port);
    ~UdpReceiver();

    UdpReceiver(const UdpReceiver&) = delete;
    UdpReceiver& operator=(const UdpReceiver&) = delete;
    UdpReceiver(UdpReceiver&&) = delete;
    UdpReceiver& operator=(UdpReceiver&&) = delete;

    void start(Callback callback);
    void stop();

private:
    void receive_loop();

    int port_;
    std::atomic<bool> running_{false};
    std::thread thread_;

#ifdef _WIN32
    SOCKET sock_{INVALID_SOCKET};
#else
    int sock_{-1};
#endif

    static constexpr size_t kBufferSize = 65536;
    std::array<uint8_t, kBufferSize> buffer_{};
};
