#pragma once

#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
#include <vector>

#include "common.h"

class MultiPumpCompare {
public:
    struct TimeSeriesPoint {
        float value;
        int64_t timestamp_ms;
    };

    struct PumpTimeSeries {
        std::deque<TimeSeriesPoint> vibration_history;
        std::deque<TimeSeriesPoint> temperature_history;
        static constexpr size_t MAX_HISTORY = 500;
    };

    MultiPumpCompare();
    ~MultiPumpCompare() = default;

    void feed_reading(const SensorReading& reading);

    void ntp_sync_check(const std::map<uint8_t, int64_t>& pump_last_update_ms);

    int64_t get_ntp_offset_ms() const;

    void align_and_compare(std::map<uint8_t, float>& vibration_trends,
                           std::map<uint8_t, float>& temp_change_rates);

    const std::map<uint8_t, PumpTimeSeries>& get_pump_series() const;

private:
    float interpolate_at(const std::deque<TimeSeriesPoint>& series, int64_t target_ts) const;

    std::map<uint8_t, PumpTimeSeries> pump_series_;
    mutable std::mutex series_mutex_;

    int64_t ntp_offset_ms_ = 0;
    int64_t last_ntp_sync_ms_ = 0;
    static constexpr int64_t NTP_SYNC_INTERVAL_MS = 60000;
    static constexpr int64_t MAX_CLOCK_SKEW_MS = 500;
    static constexpr int64_t INTERPOLATION_MAX_GAP_MS = 5000;
    static constexpr size_t MIN_INTERP_POINTS = 2;
};
