#pragma once

#include <cstdint>
#include <vector>
#include <map>
#include <thread>
#include <atomic>
#include <mutex>
#include <functional>

#include "common.h"
#include "multi_pump_compare.h"

using HealthRankingCallback = std::function<void(const std::vector<HealthScore>&)>;

class HealthScorer {
public:
    HealthScorer();
    ~HealthScorer();

    HealthScorer(const HealthScorer&) = delete;
    HealthScorer& operator=(const HealthScorer&) = delete;

    void start(int interval_ms, HealthRankingCallback callback);
    void stop();

    void update_pump_data(uint8_t pump_id, float health_index, float rul_days,
                          uint8_t fault_type, float confidence,
                          float vibration_trend, float temp_change_rate);

    void feed_sensor_reading(const SensorReading& reading);

    std::vector<HealthScore> get_current_ranking() const;

    int64_t get_ntp_offset_ms() const;

    MultiPumpCompare& get_multi_pump_compare() { return multi_pump_compare_; }

private:
    struct PumpHealthData {
        float health_index = 1.0f;
        float rul_days = 365.0f;
        uint8_t last_fault_type = 0;
        float last_confidence = 0.0f;
        float vibration_trend = 0.0f;
        float temp_change_rate = 0.0f;
        float vibration_score = 1.0f;
        float temperature_score = 1.0f;
        float rul_score = 1.0f;
        float fault_probability_score = 1.0f;
        float degradation_score = 1.0f;
        int64_t last_update_ms = 0;
    };

    void scoring_loop();
    std::vector<HealthScore> compute_ranking();
    float compute_vibration_score(float health_index, float vibration_trend);
    float compute_temperature_score(float health_index, float temp_change_rate);
    float compute_rul_score(float rul_days);
    float compute_fault_probability_score(uint8_t fault_type, float confidence);
    float compute_degradation_score(float health_index, float vibration_trend, float temp_change_rate);
    float compute_overall_score(const PumpHealthData& data);

    std::map<uint8_t, PumpHealthData> pump_data_;
    mutable std::mutex data_mutex_;

    MultiPumpCompare multi_pump_compare_;

    HealthRankingCallback callback_;
    int interval_ms_ = 5000;
    std::atomic<bool> running_{false};
    std::thread scoring_thread_;

    static constexpr float W_VIBRATION = 0.25f;
    static constexpr float W_TEMPERATURE = 0.20f;
    static constexpr float W_RUL = 0.25f;
    static constexpr float W_FAULT_PROB = 0.15f;
    static constexpr float W_DEGRADATION = 0.15f;
};
