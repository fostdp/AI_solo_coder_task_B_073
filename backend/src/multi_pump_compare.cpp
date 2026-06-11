#include <algorithm>
#include <chrono>
#include <cmath>
#include <spdlog/spdlog.h>

#include "multi_pump_compare.h"

MultiPumpCompare::MultiPumpCompare() {}

void MultiPumpCompare::feed_reading(const SensorReading& reading) {
    std::lock_guard<std::mutex> lock(series_mutex_);
    auto& series = pump_series_[reading.pump_id];

    int64_t adjusted_ts = reading.timestamp_ms + ntp_offset_ms_;

    TimeSeriesPoint pt;
    pt.value = reading.value;
    pt.timestamp_ms = adjusted_ts;

    if (reading.sensor_type == 1) {
        series.vibration_history.push_back(pt);
        while (series.vibration_history.size() > PumpTimeSeries::MAX_HISTORY)
            series.vibration_history.pop_front();
    } else if (reading.sensor_type == 2) {
        series.temperature_history.push_back(pt);
        while (series.temperature_history.size() > PumpTimeSeries::MAX_HISTORY)
            series.temperature_history.pop_front();
    }
}

void MultiPumpCompare::ntp_sync_check(const std::map<uint8_t, int64_t>& pump_last_update_ms) {
    int64_t now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();

    if (last_ntp_sync_ms_ > 0 && (now_ms - last_ntp_sync_ms_) < NTP_SYNC_INTERVAL_MS) {
        return;
    }

    int64_t max_skew = 0;
    for (const auto& [pid, ts] : pump_last_update_ms) {
        if (ts == 0) continue;
        int64_t data_age = now_ms - ts;
        if (data_age < 0) {
            int64_t skew = -data_age;
            if (skew > max_skew) max_skew = skew;
        }
    }

    if (max_skew > MAX_CLOCK_SKEW_MS) {
        int64_t min_ts = std::numeric_limits<int64_t>::max();
        int64_t max_ts = std::numeric_limits<int64_t>::min();
        int count = 0;
        for (const auto& [pid, ts] : pump_last_update_ms) {
            if (ts == 0) continue;
            min_ts = std::min(min_ts, ts);
            max_ts = std::max(max_ts, ts);
            count++;
        }
        if (count >= 2) {
            int64_t new_offset = ntp_offset_ms_ - (max_ts - min_ts) / 2;
            if (std::abs(new_offset - ntp_offset_ms_) > MAX_CLOCK_SKEW_MS) {
                ntp_offset_ms_ = new_offset;
                spdlog::get("multi_pump_compare")->warn(
                    "NTP offset adjusted to {}ms due to clock skew detection", ntp_offset_ms_);
            }
        }
    }

    last_ntp_sync_ms_ = now_ms;
}

int64_t MultiPumpCompare::get_ntp_offset_ms() const {
    return ntp_offset_ms_;
}

float MultiPumpCompare::interpolate_at(const std::deque<TimeSeriesPoint>& series, int64_t target_ts) const {
    if (series.size() < MIN_INTERP_POINTS) {
        if (series.empty()) return 0.0f;
        return series.back().value;
    }

    size_t lo = 0;
    for (size_t i = 0; i < series.size(); i++) {
        if (series[i].timestamp_ms <= target_ts) lo = i;
        else break;
    }

    if (lo == series.size() - 1) return series.back().value;
    if (lo == 0 && series[0].timestamp_ms > target_ts) return series.front().value;

    const auto& p0 = series[lo];
    const auto& p1 = series[lo + 1];
    int64_t gap = p1.timestamp_ms - p0.timestamp_ms;
    if (gap > INTERPOLATION_MAX_GAP_MS || gap <= 0) return p0.value;

    float alpha = static_cast<float>(target_ts - p0.timestamp_ms) / static_cast<float>(gap);
    alpha = std::max(0.0f, std::min(1.0f, alpha));
    return p0.value * (1.0f - alpha) + p1.value * alpha;
}

void MultiPumpCompare::align_and_compare(std::map<uint8_t, float>& vibration_trends,
                                          std::map<uint8_t, float>& temp_change_rates) {
    std::lock_guard<std::mutex> lock(series_mutex_);
    if (pump_series_.size() < 2) return;

    int64_t latest_ts = 0;
    for (const auto& [pid, series] : pump_series_) {
        if (!series.vibration_history.empty())
            latest_ts = std::max(latest_ts, series.vibration_history.back().timestamp_ms);
        if (!series.temperature_history.empty())
            latest_ts = std::max(latest_ts, series.temperature_history.back().timestamp_ms);
    }

    for (auto& [pid, series] : pump_series_) {
        if (series.vibration_history.size() >= MIN_INTERP_POINTS) {
            float interp_vib = interpolate_at(series.vibration_history, latest_ts);
            if (interp_vib > 0.0f) {
                vibration_trends[pid] = interp_vib;
            }
        }
        if (series.temperature_history.size() >= MIN_INTERP_POINTS) {
            float interp_temp = interpolate_at(series.temperature_history, latest_ts);
            if (interp_temp > 0.0f) {
                temp_change_rates[pid] = interp_temp;
            }
        }
    }
}

const std::map<uint8_t, MultiPumpCompare::PumpTimeSeries>& MultiPumpCompare::get_pump_series() const {
    return pump_series_;
}
