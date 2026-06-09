#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>
#include <thread>
#include <atomic>
#include <array>
#include <mutex>
#include <condition_variable>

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

    explicit UdpReceiver(int port, int worker_threads = 4);
    ~UdpReceiver();

    UdpReceiver(const UdpReceiver&) = delete;
    UdpReceiver& operator=(const UdpReceiver&) = delete;
    UdpReceiver(UdpReceiver&&) = delete;
    UdpReceiver& operator=(UdpReceiver&&) = delete;

    void start(Callback callback);
    void stop();

private:
    struct RingEntry {
        std::vector<uint8_t> data;
        std::string source;
        size_t size = 0;
        bool valid = false;
    };

    void receive_loop();
    void worker_loop(int worker_id);

    int port_;
    int num_workers_;
    std::atomic<bool> running_{false};
    std::thread recv_thread_;
    std::vector<std::thread> worker_threads_;

#ifdef _WIN32
    SOCKET sock_{INVALID_SOCKET};
#else
    int sock_{-1};
#endif

    static constexpr size_t kBufferSize = 65536;
    static constexpr size_t kRingSize = 4096;
    static constexpr size_t kRingMask = kRingSize - 1;

    std::array<RingEntry, kRingSize> ring_;
    std::atomic<size_t> write_pos_{0};
    std::atomic<size_t> read_pos_{0};

    Callback callback_;

    std::atomic<uint64_t> total_received_{0};
    std::atomic<uint64_t> total_processed_{0};
    std::atomic<uint64_t> total_dropped_{0};
};
