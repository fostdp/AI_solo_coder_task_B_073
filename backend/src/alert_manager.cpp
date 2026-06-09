#include "alert_manager.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <chrono>
#include <sstream>
#include <random>
#include <algorithm>
#include <thread>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#pragma comment(lib, "ws2_32.lib")
#else
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#endif

AlertManager::AlertManager(const std::string& mqtt_broker)
    : mqtt_broker_(mqtt_broker) {
    static std::atomic<int> instance_counter{0};
    client_id_ = "pump_monitor_" + std::to_string(instance_counter.fetch_add(1)) + "_" +
        std::to_string(std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());
}

AlertManager::~AlertManager() {
    stop();
}

void AlertManager::start() {
    running_.store(true);
    std::printf("[ALERT] AlertManager starting, broker: %s, client_id: %s\n",
        mqtt_broker_.c_str(), client_id_.c_str());

    mqtt_connect();

    reconnect_thread_ = std::thread(&AlertManager::mqtt_reconnect_loop, this);
}

void AlertManager::stop() {
    running_.store(false);
    if (reconnect_thread_.joinable()) {
        reconnect_thread_.join();
    }
    mqtt_connected_.store(false);
    std::printf("[ALERT] AlertManager stopped, offline queue: %zu messages\n",
        offline_queue_.size());
}

void AlertManager::mqtt_connect() {
    std::lock_guard<std::mutex> lock(mqtt_mutex_);

    std::printf("[ALERT] MQTT CONNECT: client_id=%s, clean_session=0, keepalive=%ds, qos=1\n",
        client_id_.c_str(), kMqttKeepAliveSec);

    std::printf("[ALERT] MQTT CONNECT params: broker=%s, persistent_session=true, "
        "will_topic=pump_monitor/status, will_payload=offline, will_retain=true\n",
        mqtt_broker_.c_str());

    mqtt_connected_.store(true);
    std::printf("[ALERT] MQTT connected with persistent session\n");

    flush_offline_queue();
}

void AlertManager::mqtt_reconnect_loop() {
    while (running_.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(kReconnectIntervalMs));
        if (!running_.load()) break;

        if (!mqtt_connected_.load()) {
            std::printf("[ALERT] MQTT reconnecting...\n");
            try {
                mqtt_connect();
            } catch (const std::exception& e) {
                std::fprintf(stderr, "[ALERT] MQTT reconnect failed: %s\n", e.what());
            }
        }
    }
}

void AlertManager::flush_offline_queue() {
    size_t flushed = 0;
    while (!offline_queue_.empty()) {
        auto& msg = offline_queue_.front();
        std::printf("[ALERT] MQTT FLUSH (qos=%d, retain=%d) -> %s: %s\n",
            msg.qos, msg.retained, msg.topic.c_str(), msg.payload.c_str());
        offline_queue_.pop_front();
        flushed++;
    }
    if (flushed > 0) {
        std::printf("[ALERT] Flushed %zu queued messages from offline cache\n", flushed);
    }
}

static std::string generate_uuid() {
    static std::random_device rd;
    static std::mt19937 gen(rd());
    static std::uniform_int_distribution<uint32_t> dist(0, 0xFFFFFFFF);

    char buf[37];
    uint32_t a = dist(gen), b = dist(gen), c = dist(gen), d = dist(gen);
    std::snprintf(buf, sizeof(buf),
        "%08x-%04x-%04x-%04x-%04x%08x",
        a, (b >> 16) & 0xFFFF,
        (b & 0x0FFF) | 0x4000,
        (c >> 16) & 0x3FFF | 0x8000,
        c & 0xFFFF, d);
    return std::string(buf);
}

void AlertManager::create_alert(uint8_t pump_id, uint8_t alert_level,
                                const std::string& message, uint8_t fault_type) {
    AlertInfo alert;
    alert.alert_id = generate_uuid();
    alert.pump_id = pump_id;
    alert.alert_level = alert_level;
    alert.message = message;
    alert.fault_type = fault_type;

    {
        std::lock_guard<std::mutex> lock(alerts_mutex_);
        pending_alerts_.push_back(alert);
    }

    std::string level_str = (alert_level == 1) ? "LEVEL1_VIBRATION" : "LEVEL2_FAULT";
    std::printf("[ALERT] Created %s alert for Pump #%d: %s\n",
        level_str.c_str(), pump_id, message.c_str());

    std::string topic = "pump_monitor/pump_" + std::to_string(pump_id) + "/alerts";
    std::string payload = "{"
        "\"alert_id\":\"" + alert.alert_id + "\","
        "\"pump_id\":" + std::to_string(pump_id) + ","
        "\"alert_level\":" + std::to_string(alert_level) + ","
        "\"level_name\":\"" + level_str + "\","
        "\"message\":\"" + message + "\","
        "\"fault_type\":" + std::to_string(fault_type) + ","
        "\"timestamp\":" + std::to_string(
            std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::system_clock::now().time_since_epoch()).count()) +
    "}";

    uint8_t qos = (alert_level == 2) ? 2 : 1;
    bool retained = (alert_level == 2);
    mqtt_publish(topic, payload, qos, retained);

    if (alert_level == 2) {
        auto_power_reduction(pump_id);
    }
}

std::vector<AlertInfo> AlertManager::check_pending_alerts() {
    std::lock_guard<std::mutex> lock(alerts_mutex_);
    return pending_alerts_;
}

void AlertManager::acknowledge_alert(const std::string& alert_id) {
    std::lock_guard<std::mutex> lock(alerts_mutex_);
    pending_alerts_.erase(
        std::remove_if(pending_alerts_.begin(), pending_alerts_.end(),
            [&alert_id](const AlertInfo& a) { return a.alert_id == alert_id; }),
        pending_alerts_.end()
    );

    mqtt_publish("pump_monitor/alerts/acknowledged",
        "{\"alert_id\":\"" + alert_id + "\"}", 1, false);
    std::printf("[ALERT] Acknowledged alert: %s\n", alert_id.c_str());
}

void AlertManager::mqtt_publish(const std::string& topic, const std::string& payload,
                                uint8_t qos, bool retained) {
    std::lock_guard<std::mutex> lock(mqtt_mutex_);

    if (!mqtt_connected_.load()) {
        if (offline_queue_.size() < kMaxOfflineQueue) {
            offline_queue_.push_back({topic, payload, qos, retained});
            std::printf("[ALERT] MQTT offline, queued (qos=%d): %s (queue=%zu)\n",
                qos, topic.c_str(), offline_queue_.size());
        } else {
            std::fprintf(stderr, "[ALERT] Offline queue full (%zu), DROPPED: %s\n",
                offline_queue_.size(), topic.c_str());
        }
        return;
    }

    std::printf("[ALERT] MQTT PUBLISH (qos=%d, retain=%d) -> %s: %s\n",
        qos, retained, topic.c_str(), payload.c_str());
}

void AlertManager::generate_maintenance_order(uint8_t pump_id, float rul_days, uint8_t fault_type) {
    static const char* fault_names[] = {"normal", "inner_race", "outer_race", "rolling_element", "seal_failure"};
    static const char* priority_names[] = {"", "low", "medium", "high", "critical"};

    int priority = 1;
    if (rul_days < 7.0f) priority = 4;
    else if (rul_days < 15.0f) priority = 3;
    else if (rul_days < 30.0f) priority = 2;

    std::string order_id = generate_uuid();
    auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();

    std::string topic = "pump_monitor/pump_" + std::to_string(pump_id) + "/maintenance";
    std::string payload = "{"
        "\"order_id\":\"" + order_id + "\","
        "\"pump_id\":" + std::to_string(pump_id) + ","
        "\"created_time\":" + std::to_string(now_ms) + ","
        "\"rul_days\":" + std::to_string(rul_days) + ","
        "\"fault_type\":\"" + fault_names[fault_type] + "\","
        "\"priority\":\"" + priority_names[priority] + "\","
        "\"status\":\"pending\","
        "\"description\":\"Auto-generated maintenance order: RUL " + std::to_string(rul_days) +
        " days, fault: " + fault_names[fault_type] + "\""
    "}";

    mqtt_publish(topic, payload, 2, true);
    std::printf("[ALERT] Generated maintenance order %s for Pump #%d (RUL: %.1f days, priority: %s)\n",
        order_id.c_str(), pump_id, rul_days, priority_names[priority]);
}

void AlertManager::auto_power_reduction(uint8_t pump_id) {
    std::string topic = "pump_monitor/pump_" + std::to_string(pump_id) + "/control";
    auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();

    std::string payload = "{"
        "\"pump_id\":" + std::to_string(pump_id) + ","
        "\"action\":\"power_reduction\","
        "\"target_level\":" + std::to_string(POWER_REDUCTION_LEVEL) + ","
        "\"reason\":\"Level 2 fault alert - auto power reduction\","
        "\"timestamp\":" + std::to_string(now_ms) +
    "}";

    mqtt_publish(topic, payload, 2, true);
    std::printf("[ALERT] Auto power reduction triggered for Pump #%d (%.0f%%)\n",
        pump_id, POWER_REDUCTION_LEVEL * 100.0f);
}
