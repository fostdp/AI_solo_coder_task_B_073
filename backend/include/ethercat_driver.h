#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include <thread>
#include <atomic>
#include <array>
#include <functional>
#include <map>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#endif

#include "common.h"

class EtherCATDriver {
public:
    explicit EtherCATDriver(int port, int worker_threads = 4);
    ~EtherCATDriver();

    EtherCATDriver(const EtherCATDriver&) = delete;
    EtherCATDriver& operator=(const EtherCATDriver&) = delete;

    using DataCallback = std::function<void(const std::vector<SensorReading>&)>;

    void start(DataCallback callback);
    void stop();

    uint64_t total_received() const { return total_received_.load(); }
    uint64_t total_processed() const { return total_processed_.load(); }
    uint64_t total_dropped() const { return total_dropped_.load(); }

private:
    struct RingEntry {
        std::vector<uint8_t> data;
        std::string source;
        size_t size = 0;
        std::atomic<bool> claimed{false};
    };

    void receive_loop();
    void worker_loop(int worker_id);
    std::vector<SensorReading> parse_frame(const uint8_t* data, size_t len);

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
    static constexpr uint16_t kEtherCATMagic = 0xECA7;

    std::array<RingEntry, kRingSize> ring_;
    std::atomic<size_t> write_pos_{0};
    std::atomic<size_t> read_pos_{0};

    DataCallback data_callback_;

    std::atomic<uint64_t> total_received_{0};
    std::atomic<uint64_t> total_processed_{0};
    std::atomic<uint64_t> total_dropped_{0};
};
