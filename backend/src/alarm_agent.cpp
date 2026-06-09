#include "alarm_agent.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <chrono>
#include <sstream>
#include <random>
#include <algorithm>
#include <thread>

AlarmAgent::AlarmAgent(const std::string& mqtt_broker)
    : mqtt_broker_(mqtt_broker) {
    static std::atomic<int> instance_counter{0};
    client_id_ = "pump_monitor_" + std::to_string(instance_counter.fetch_add(1)) + "_" +
        std::to_string(std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());
}

AlarmAgent::~AlarmAgent() {
    stop();
}

void AlarmAgent::start(AlertCallback callback) {
    callback_ = std::move(callback);
    running_.store(true);
    mqtt_connect();
    reconnect_thread_ = std::thread(&AlarmAgent::mqtt_reconnect_loop, this);
    std::printf("[ALARM] Started, broker: %s, client_id: %s\n",
        mqtt_broker_.c_str(), client_id_.c_str());
}

void AlarmAgent::stop() {
    running_.store(false);
    if (reconnect_thread_.joinable()) {
        reconnect_thread_.join();
    }
    mqtt_connected_.store(false);
    std::printf("[ALARM] Stopped, offline queue: %zu messages\n", offline_queue_.size());
}

void AlarmAgent::on_diagnosis(uint8_t pump_id, const DiagnosisResult& diag) {
    if (diag.severity >= 2) {
        evaluate_and_alert(pump_id, diag.severity, diag.fault_type,
            diag.confidence, diag.details);
    }
}

void AlarmAgent::on_prediction(uint8_t pump_id, const PredictionResult& pred, const WorkOrder& order) {
    if (pred.rul_days < 30.0f) {
        create_alert(pump_id, 2,
            "Low RUL: " + std::to_string(pred.rul_days) + " days remaining",
            order.fault_type);
    }

    if (order.priority > 0) {
        std::string topic = "pump_monitor/pump_" + std::to_string(pump_id) + "/maintenance";
        std::string payload = "{"
            "\"order_id\":\"" + order.order_id + "\","
            "\"pump_id\":" + std::to_string(pump_id) + ","
            "\"rul_days\":" + std::to_string(pred.rul_days) + ","
            "\"priority\":" + std::to_string(order.priority) + ","
            "\"description\":\"" + order.description + "\""
        "}";
        mqtt_publish(topic, payload, 2, true);
    }
}

void AlarmAgent::evaluate_and_alert(uint8_t pump_id, uint8_t severity,
    uint8_t fault_type, float confidence, const std::string& detail) {
    uint8_t alert_level = (severity >= 3) ? 2 : 1;

    static const char* fault_names[] = {"normal", "inner_race", "outer_race", "rolling_element", "seal_failure"};
    static const char* severity_names[] = {"none", "minor", "moderate", "severe", "critical"};

    std::string msg = "Fault detected: " + std::string(fault_names[fault_type]) +
        " (severity: " + severity_names[severity] +
        ", confidence: " + std::to_string(confidence) + ")";

    create_alert(pump_id, alert_level, msg, fault_type);
}

void AlarmAgent::acknowledge_alert(const std::string& alert_id) {
    {
        std::lock_guard<std::mutex> lock(alerts_mutex_);
        pending_alerts_.erase(
            std::remove_if(pending_alerts_.begin(), pending_alerts_.end(),
                [&alert_id](const AlertInfo& a) { return a.alert_id == alert_id; }),
            pending_alerts_.end()
        );
    }

    mqtt_publish("pump_monitor/alerts/acknowledged",
        "{\"alert_id\":\"" + alert_id + "\"}", 1, false);
    std::printf("[ALARM] Acknowledged alert: %s\n", alert_id.c_str());
}

std::string AlarmAgent::generate_uuid() {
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

void AlarmAgent::create_alert(uint8_t pump_id, uint8_t alert_level,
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
    std::printf("[ALARM] Created %s alert for Pump #%d: %s\n",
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

    if (callback_) {
        AlertEvent evt;
        evt.pump_id = pump_id;
        evt.alert_level = alert_level;
        evt.fault_type = fault_type;
        evt.message = message;
        evt.rul_days = 0.0f;
        callback_(evt);
    }
}

void AlarmAgent::mqtt_connect() {
    std::lock_guard<std::mutex> lock(mqtt_mutex_);
    std::printf("[ALARM] MQTT CONNECT: client_id=%s, clean_session=0, keepalive=%ds\n",
        client_id_.c_str(), kMqttKeepAliveSec);
    mqtt_connected_.store(true);
    flush_offline_queue();
}

void AlarmAgent::mqtt_reconnect_loop() {
    while (running_.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(kReconnectIntervalMs));
        if (!running_.load()) break;
        if (!mqtt_connected_.load()) {
            std::printf("[ALARM] MQTT reconnecting...\n");
            try {
                mqtt_connect();
            } catch (const std::exception& e) {
                std::fprintf(stderr, "[ALARM] MQTT reconnect failed: %s\n", e.what());
            }
        }
    }
}

void AlarmAgent::flush_offline_queue() {
    size_t flushed = 0;
    while (!offline_queue_.empty()) {
        auto& msg = offline_queue_.front();
        std::printf("[ALARM] MQTT FLUSH (qos=%d, retain=%d) -> %s: %s\n",
            msg.qos, msg.retained, msg.topic.c_str(), msg.payload.c_str());
        offline_queue_.pop_front();
        flushed++;
    }
    if (flushed > 0) {
        std::printf("[ALARM] Flushed %zu queued messages from offline cache\n", flushed);
    }
}

void AlarmAgent::mqtt_publish(const std::string& topic, const std::string& payload,
                              uint8_t qos, bool retained) {
    std::lock_guard<std::mutex> lock(mqtt_mutex_);
    if (!mqtt_connected_.load()) {
        if (offline_queue_.size() < kMaxOfflineQueue) {
            offline_queue_.push_back({topic, payload, qos, retained});
            std::printf("[ALARM] MQTT offline, queued (qos=%d): %s (queue=%zu)\n",
                qos, topic.c_str(), offline_queue_.size());
        } else {
            std::fprintf(stderr, "[ALARM] Offline queue full (%zu), DROPPED: %s\n",
                offline_queue_.size(), topic.c_str());
        }
        return;
    }
    std::printf("[ALARM] MQTT PUBLISH (qos=%d, retain=%d) -> %s: %s\n",
        qos, retained, topic.c_str(), payload.c_str());
}

void AlarmAgent::auto_power_reduction(uint8_t pump_id) {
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
    std::printf("[ALARM] Auto power reduction triggered for Pump #%d (%.0f%%)\n",
        pump_id, POWER_REDUCTION_LEVEL * 100.0f);
}
