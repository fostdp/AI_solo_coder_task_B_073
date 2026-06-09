#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include <mutex>
#include <atomic>

struct AlertInfo {
    std::string alert_id;
    uint8_t pump_id;
    uint8_t alert_level;
    std::string message;
    uint8_t fault_type;
};

class AlertManager {
public:
    explicit AlertManager(const std::string& mqtt_broker);
    ~AlertManager();

    void start();
    void stop();

    void create_alert(uint8_t pump_id, uint8_t alert_level,
                      const std::string& message, uint8_t fault_type);
    std::vector<AlertInfo> check_pending_alerts();
    void acknowledge_alert(const std::string& alert_id);

private:
    void mqtt_publish(const std::string& topic, const std::string& payload);
    void generate_maintenance_order(uint8_t pump_id, float rul_days, uint8_t fault_type);
    void auto_power_reduction(uint8_t pump_id);

    std::string mqtt_broker_;
    std::mutex alerts_mutex_;
    std::vector<AlertInfo> pending_alerts_;
    std::atomic<bool> running_{false};
    bool mqtt_connected_ = false;

    static constexpr float POWER_REDUCTION_LEVEL = 0.7f;
    static constexpr float RUL_MAINTENANCE_THRESHOLD = 30.0f;
};
