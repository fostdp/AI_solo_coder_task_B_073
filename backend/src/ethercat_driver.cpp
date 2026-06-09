#include "ethercat_driver.h"
#include <nlohmann/json.hpp>
#include <cstdio>
#include <cstring>

#ifdef _WIN32
#pragma comment(lib, "ws2_32.lib")
#endif

EtherCATDriver::EtherCATDriver(int port, int worker_threads)
    : port_(port), num_workers_(worker_threads) {
    for (auto& entry : ring_) {
        entry.data.resize(kBufferSize);
        entry.claimed.store(false);
    }
}

EtherCATDriver::~EtherCATDriver() {
    stop();
}

void EtherCATDriver::start(DataCallback callback) {
    if (running_.load()) return;

    data_callback_ = std::move(callback);

#ifdef _WIN32
    WSADATA wsa_data;
    if (WSAStartup(MAKEWORD(2, 2), &wsa_data) != 0) return;
#endif

#ifdef _WIN32
    sock_ = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock_ == INVALID_SOCKET) { WSACleanup(); return; }
#else
    sock_ = socket(AF_INET, SOCK_DGRAM, 0);
    if (sock_ < 0) return;
#endif

    int rcvbuf = 4 * 1024 * 1024;
    setsockopt(sock_, SOL_SOCKET, SO_RCVBUF,
        reinterpret_cast<const char*>(&rcvbuf), sizeof(rcvbuf));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(static_cast<uint16_t>(port_));

    if (bind(sock_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
#ifdef _WIN32
        closesocket(sock_); sock_ = INVALID_SOCKET; WSACleanup();
#else
        close(sock_); sock_ = -1;
#endif
        return;
    }

    running_.store(true);
    write_pos_.store(0, std::memory_order_relaxed);
    read_pos_.store(0, std::memory_order_relaxed);

    worker_threads_.reserve(num_workers_);
    for (int i = 0; i < num_workers_; ++i) {
        worker_threads_.emplace_back(&EtherCATDriver::worker_loop, this, i);
    }

    recv_thread_ = std::thread(&EtherCATDriver::receive_loop, this);

    std::printf("[ETHERCAT] Started: port=%d, workers=%d, ring=%zu, rcvbuf=4MB\n",
        port_, num_workers_, kRingSize);
}

void EtherCATDriver::receive_loop() {
    std::array<uint8_t, kBufferSize> local_buf{};

    while (running_.load()) {
        sockaddr_in src_addr{};
        socklen_t src_addr_len = sizeof(src_addr);

        int recv_len = recvfrom(
            sock_,
            reinterpret_cast<char*>(local_buf.data()),
            static_cast<int>(kBufferSize),
            0,
            reinterpret_cast<sockaddr*>(&src_addr),
            &src_addr_len
        );

        if (!running_.load()) break;
        if (recv_len <= 0) continue;

        size_t wp = write_pos_.load(std::memory_order_relaxed);
        size_t rp = read_pos_.load(std::memory_order_acquire);
        size_t available = wp - rp;

        if (available >= kRingSize) {
            total_dropped_.fetch_add(1, std::memory_order_relaxed);
            continue;
        }

        size_t slot = wp & kRingMask;
        auto& entry = ring_[slot];

        if (entry.data.size() < static_cast<size_t>(recv_len)) {
            entry.data.resize(recv_len);
        }
        std::memcpy(entry.data.data(), local_buf.data(), recv_len);
        entry.size = static_cast<size_t>(recv_len);
        entry.claimed.store(false, std::memory_order_relaxed);

        char src_ip[INET_ADDRSTRLEN];
        inet_ntop(AF_INET, &src_addr.sin_addr, src_ip, sizeof(src_ip));
        entry.source = src_ip;

        write_pos_.store(wp + 1, std::memory_order_release);
        total_received_.fetch_add(1, std::memory_order_relaxed);
    }
}

void EtherCATDriver::worker_loop(int worker_id) {
    std::printf("[ETHERCAT] Worker %d started\n", worker_id);

    while (running_.load()) {
        size_t rp = read_pos_.load(std::memory_order_relaxed);
        size_t wp = write_pos_.load(std::memory_order_acquire);

        if (rp >= wp) {
            std::this_thread::sleep_for(std::chrono::microseconds(50));
            continue;
        }

        size_t slot = rp & kRingMask;
        auto& entry = ring_[slot];

        bool expected = false;
        if (entry.claimed.compare_exchange_strong(expected, true,
                std::memory_order_acq_rel)) {
            if (data_callback_ && entry.size > 0) {
                auto readings = parse_frame(entry.data.data(), entry.size);
                if (!readings.empty()) {
                    data_callback_(readings);
                }
            }
            total_processed_.fetch_add(1, std::memory_order_relaxed);
        }

        size_t next_rp = rp + 1;
        if (read_pos_.compare_exchange_weak(rp, next_rp,
                std::memory_order_acq_rel)) {
            entry.claimed.store(false, std::memory_order_release);
        }
    }

    std::printf("[ETHERCAT] Worker %d stopped (processed=%llu, dropped=%llu)\n",
        worker_id,
        (unsigned long long)total_processed_.load(),
        (unsigned long long)total_dropped_.load());
}

std::vector<SensorReading> EtherCATDriver::parse_frame(const uint8_t* data, size_t len) {
    std::vector<SensorReading> result;
    if (len < 8) return result;

    uint16_t magic = (static_cast<uint16_t>(data[0]) << 8) | data[1];
    if (magic != kEtherCATMagic) return result;

    const uint8_t* json_start = data + 8;
    size_t json_len = len - 8;

    try {
        auto j = nlohmann::json::parse(json_start, json_start + json_len);
        if (!j.contains("readings") || !j["readings"].is_array()) return result;

        for (const auto& r : j["readings"]) {
            SensorReading reading;
            reading.pump_id = r.value("pump_id", (uint8_t)0);
            reading.sensor_id = r.value("sensor_id", (uint16_t)0);
            reading.sensor_type = r.value("sensor_type", (uint8_t)0);
            reading.location = r.value("location", std::string(""));
            reading.value = r.value("value", 0.0f);
            reading.timestamp_ms = r.value("timestamp", (int64_t)0);
            result.push_back(std::move(reading));
        }
    } catch (const nlohmann::json::parse_error&) {}

    return result;
}

void EtherCATDriver::stop() {
    if (!running_.load()) return;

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

    if (recv_thread_.joinable()) {
        recv_thread_.join();
    }

    for (auto& t : worker_threads_) {
        if (t.joinable()) {
            t.join();
        }
    }
    worker_threads_.clear();

#ifdef _WIN32
    WSACleanup();
#endif

    std::printf("[ETHERCAT] Stopped: received=%llu, processed=%llu, dropped=%llu\n",
        (unsigned long long)total_received_.load(),
        (unsigned long long)total_processed_.load(),
        (unsigned long long)total_dropped_.load());
}
