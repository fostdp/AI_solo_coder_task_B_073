#include "udp_receiver.h"

#ifdef _WIN32
#pragma comment(lib, "ws2_32.lib")
#endif

UdpReceiver::UdpReceiver(int port)
    : port_(port) {
}

UdpReceiver::~UdpReceiver() {
    stop();
}

void UdpReceiver::start(Callback callback) {
    if (running_.load()) {
        return;
    }

#ifdef _WIN32
    WSADATA wsa_data;
    if (WSAStartup(MAKEWORD(2, 2), &wsa_data) != 0) {
        return;
    }
#endif

#ifdef _WIN32
    sock_ = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock_ == INVALID_SOCKET) {
        WSACleanup();
        return;
    }
#else
    sock_ = socket(AF_INET, SOCK_DGRAM, 0);
    if (sock_ < 0) {
        return;
    }
#endif

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(static_cast<uint16_t>(port_));

    if (bind(sock_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
#ifdef _WIN32
        closesocket(sock_);
        sock_ = INVALID_SOCKET;
        WSACleanup();
#else
        close(sock_);
        sock_ = -1;
#endif
        return;
    }

    running_.store(true);
    thread_ = std::thread([this, cb = std::move(callback)]() {
        while (running_.load()) {
            sockaddr_in src_addr{};
            socklen_t src_addr_len = sizeof(src_addr);

            int recv_len = recvfrom(
                sock_,
                reinterpret_cast<char*>(buffer_.data()),
                static_cast<int>(kBufferSize),
                0,
                reinterpret_cast<sockaddr*>(&src_addr),
                &src_addr_len
            );

            if (!running_.load()) {
                break;
            }

            if (recv_len > 0) {
                char src_ip[INET_ADDRSTRLEN];
                inet_ntop(AF_INET, &src_addr.sin_addr, src_ip, sizeof(src_ip));
                cb(buffer_.data(), static_cast<size_t>(recv_len), std::string(src_ip));
            }
        }
    });
}

void UdpReceiver::stop() {
    if (!running_.load()) {
        return;
    }

    running_.store(false);

#ifdef _WIN32
    if (sock_ != INVALID_SOCKET) {
        closesocket(sock_);
        sock_ = INVALID_SOCKET;
    }
#else
    if (sock_ >= 0) {
        close(sock_);
        sock_ = -1;
    }
#endif

    if (thread_.joinable()) {
        thread_.join();
    }

#ifdef _WIN32
    WSACleanup();
#endif
}
