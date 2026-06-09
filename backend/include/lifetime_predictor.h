#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include <map>
#include <deque>
#include <thread>
#include <atomic>
#include <mutex>
#include <functional>

#include "common.h"

using PredictionCallback = std::function<void(uint8_t pump_id, const PredictionResult&, const WorkOrder&)>;

class LifetimePredictor {
public:
    LifetimePredictor();
    ~LifetimePredictor();

    LifetimePredictor(const LifetimePredictor&) = delete;
    LifetimePredictor& operator=(const LifetimePredictor&) = delete;

    void start(int interval_ms, PredictionCallback callback);
    void stop();

    void feed(const SensorReading& reading);
    void notify_bearing_replacement(uint8_t pump_id);

private:
    struct PumpHistory {
        std::deque<float> temp_values;
        std::deque<float> vibration_rms_values;
        std::deque<int64_t> timestamps;
        float smoothed_temp_rate = 0.0f;
        float smoothed_vib_rate = 0.0f;
        float alpha = 0.3f;
        float beta = 0.1f;
        float health_index = 1.0f;
        float last_rul = 365.0f;
        int64_t last_replacement_ts = 0;
        float baseline_temp = 0.0f;
        float baseline_vib = 0.0f;
        bool baseline_established = false;
        std::vector<SensorReading> latest_readings;
    };

    void prediction_loop();
    PredictionResult predict(uint8_t pump_id, const std::vector<SensorReading>& readings);
    WorkOrder generate_work_order(uint8_t pump_id, float rul_days, uint8_t fault_type);
    float compute_rms(const std::vector<float>& signal);
    float exponential_smooth(float current, float previous, float alpha);

    std::map<uint8_t, PumpHistory> history_;
    std::mutex history_mutex_;

    PredictionCallback callback_;
    int interval_ms_ = 30000;
    std::atomic<bool> running_{false};
    std::thread pred_thread_;

    static constexpr size_t MAX_HISTORY = 720;
    static constexpr float TEMP_THRESHOLD = 55.0f;
    static constexpr float VIB_THRESHOLD = 3.5f;
    static constexpr float RUL_CRITICAL = 30.0f;
    static constexpr float RUL_MAINTENANCE = 60.0f;
};
