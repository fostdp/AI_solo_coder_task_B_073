#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include <deque>
#include <thread>
#include <atomic>
#include <mutex>
#include <functional>

#include "common.h"

using AlertCallback = std::function<void(const AlertEvent&)>;

class AlarmAgent {
public:
    explicit AlarmAgent(const std::string& mqtt_broker);
    ~AlarmAgent();

    AlarmAgent(const AlarmAgent&) = delete;
    AlarmAgent& operator=(const AlarmAgent&) = delete;

    void start(AlertCallback callback);
    void stop();

    void on_diagnosis(uint8_t pump_id, const DiagnosisResult& diag);
    void on_prediction(uint8_t pump_id, const PredictionResult& pred, const WorkOrder& order);

    void acknowledge_alert(const std::string& alert_id);

private:
    void mqtt_publish(const std::string& topic, const std::string& payload,
                      uint8_t qos = 1, bool retained = false);
    void mqtt_connect();
    void mqtt_reconnect_loop();
    void flush_offline_queue();

    void evaluate_and_alert(uint8_t pump_id, uint8_t severity, uint8_t fault_type,
                            float confidence, const std::string& detail);
    void create_alert(uint8_t pump_id, uint8_t alert_level,
                      const std::string& message, uint8_t fault_type);
    void auto_power_reduction(uint8_t pump_id);

    struct MqttMessage {
        std::string topic;
        std::string payload;
        uint8_t qos;
        bool retained;
    };

    struct AlertInfo {
        std::string alert_id;
        uint8_t pump_id;
        uint8_t alert_level;
        std::string message;
        uint8_t fault_type;
    };

    static std::string generate_uuid();

    std::string mqtt_broker_;
    std::string client_id_;
    std::mutex mqtt_mutex_;
    std::deque<MqttMessage> offline_queue_;
    std::atomic<bool> mqtt_connected_{false};

    std::mutex alerts_mutex_;
    std::vector<AlertInfo> pending_alerts_;

    AlertCallback callback_;
    std::atomic<bool> running_{false};
    std::thread reconnect_thread_;

    static constexpr size_t kMaxOfflineQueue = 10000;
    static constexpr float POWER_REDUCTION_LEVEL = 0.7f;
    static constexpr int kReconnectIntervalMs = 5000;
    static constexpr int kMqttKeepAliveSec = 60;
};
