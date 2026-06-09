#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include <map>
#include <deque>
#include <cmath>

struct PredictionResult {
    float rul_days;
    float health_index;
    float temp_change_rate;
    float vibration_trend;
    float confidence;
};

struct SensorReading {
    uint8_t pump_id;
    uint16_t sensor_id;
    uint8_t sensor_type;
    std::string location;
    float value;
    int64_t timestamp_ms;
};

class DegradationPredictor {
public:
    DegradationPredictor();
    PredictionResult predict(uint8_t pump_id, const std::vector<SensorReading>& readings);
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
    };

    float compute_rms(const std::vector<float>& signal);
    float exponential_smooth(float current, float previous, float alpha);

    std::map<uint8_t, PumpHistory> history_;
    static constexpr size_t MAX_HISTORY = 720;
    static constexpr float TEMP_THRESHOLD = 55.0f;
    static constexpr float VIB_THRESHOLD = 3.5f;
    static constexpr float RUL_CRITICAL = 30.0f;
};
