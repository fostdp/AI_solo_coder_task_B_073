#include "lifetime_predictor.h"
#include <algorithm>
#include <numeric>
#include <spdlog/spdlog.h>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <cstdio>

LifetimePredictor::LifetimePredictor() {}

LifetimePredictor::~LifetimePredictor() {
    stop();
}

void LifetimePredictor::start(int interval_ms, PredictionCallback callback) {
    interval_ms_ = interval_ms;
    callback_ = std::move(callback);
    running_.store(true);
    pred_thread_ = std::thread(&LifetimePredictor::prediction_loop, this);
    spdlog::get("predictor")->info("Started with interval={}ms", interval_ms);
}

void LifetimePredictor::stop() {
    running_.store(false);
    if (pred_thread_.joinable()) {
        pred_thread_.join();
    }
    spdlog::get("predictor")->info("Stopped");
}

void LifetimePredictor::feed(const SensorReading& reading) {
    std::lock_guard<std::mutex> lock(history_mutex_);
    auto& hist = history_[reading.pump_id];
    hist.latest_readings.push_back(reading);
    if (hist.latest_readings.size() > 120) {
        hist.latest_readings.erase(hist.latest_readings.begin(),
            hist.latest_readings.begin() + (hist.latest_readings.size() - 120));
    }
}

void LifetimePredictor::notify_bearing_replacement(uint8_t pump_id) {
    std::lock_guard<std::mutex> lock(history_mutex_);
    auto it = history_.find(pump_id);
    if (it == history_.end()) return;

    auto& hist = it->second;
    hist.temp_values.clear();
    hist.vibration_rms_values.clear();
    hist.timestamps.clear();
    hist.smoothed_temp_rate = 0.0f;
    hist.smoothed_vib_rate = 0.0f;
    hist.health_index = 1.0f;
    hist.last_rul = 365.0f;
    hist.last_replacement_ts = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    hist.baseline_established = false;
    hist.baseline_temp = 0.0f;
    hist.baseline_vib = 0.0f;

    spdlog::get("predictor")->info("Bearing replacement reset for pump {}: baseline cleared, RUL=365", pump_id);
}

float LifetimePredictor::compute_rms(const std::vector<float>& signal) {
    if (signal.empty()) return 0.0f;
    float sum = 0.0f;
    for (float v : signal) sum += v * v;
    return std::sqrt(sum / static_cast<float>(signal.size()));
}

float LifetimePredictor::exponential_smooth(float current, float previous, float alpha) {
    return alpha * current + (1.0f - alpha) * previous;
}

void LifetimePredictor::prediction_loop() {
    while (running_.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(interval_ms_));
        if (!running_.load()) break;

        std::map<uint8_t, std::vector<SensorReading>> snapshot;
        {
            std::lock_guard<std::mutex> lock(history_mutex_);
            for (auto& [pump_id, hist] : history_) {
                if (!hist.latest_readings.empty()) {
                    snapshot[pump_id] = hist.latest_readings;
                }
            }
        }

        for (auto& [pump_id, readings] : snapshot) {
            try {
                auto pred = predict(pump_id, readings);

                uint8_t fault_type = 0;
                if (pred.rul_days < RUL_MAINTENANCE) {
                    fault_type = 1;
                }

                auto order = generate_work_order(pump_id, pred.rul_days, fault_type);

                if (callback_) {
                    callback_(pump_id, pred, order);
                }
            } catch (const std::exception& e) {
                spdlog::get("predictor")->error("Prediction error pump {}: {}", pump_id, e.what());
            }
        }
    }
}

WorkOrder LifetimePredictor::generate_work_order(uint8_t pump_id, float rul_days, uint8_t fault_type) {
    static const char* fault_names[] = {"normal", "inner_race", "outer_race", "rolling_element", "seal_failure"};
    static const char* priority_names[] = {"", "low", "medium", "high", "critical"};

    int priority = 0;
    if (rul_days < 7.0f) priority = 4;
    else if (rul_days < 15.0f) priority = 3;
    else if (rul_days < 30.0f) priority = 2;
    else if (rul_days < 60.0f) priority = 1;

    static std::atomic<int> order_counter{0};
    char id_buf[64];
    auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    std::snprintf(id_buf, sizeof(id_buf), "WO-%lld-%d",
        (long long)now_ms, order_counter.fetch_add(1));

    WorkOrder order;
    order.order_id = id_buf;
    order.pump_id = pump_id;
    order.rul_days = rul_days;
    order.fault_type = fault_type;
    order.priority = priority;
    if (priority > 0) {
        order.description = "Auto-generated: RUL " + std::to_string(rul_days) +
            " days, fault: " + fault_names[fault_type];
    }

    return order;
}

PredictionResult LifetimePredictor::predict(uint8_t pump_id, const std::vector<SensorReading>& readings) {
    PredictionResult result;
    result.rul_days = 365.0f;
    result.health_index = 1.0f;
    result.temp_change_rate = 0.0f;
    result.vibration_trend = 0.0f;
    result.confidence = 0.5f;

    std::lock_guard<std::mutex> lock(history_mutex_);

    if (history_.find(pump_id) == history_.end()) {
        history_[pump_id] = PumpHistory{};
    }

    auto& hist = history_[pump_id];

    std::vector<float> vibration_values;
    float avg_temp = 0.0f;
    int temp_count = 0;
    int64_t max_ts = 0;

    for (const auto& r : readings) {
        if (r.sensor_type == 1) {
            vibration_values.push_back(r.value);
        } else if (r.sensor_type == 2) {
            avg_temp += r.value;
            temp_count++;
        }
        max_ts = std::max(max_ts, r.timestamp_ms);
    }

    if (temp_count > 0) avg_temp /= temp_count;

    float vib_rms = 0.0f;
    if (!vibration_values.empty()) {
        vib_rms = compute_rms(vibration_values);
    }

    if (hist.baseline_established && hist.baseline_vib > 0.5f) {
        float vib_drop_ratio = vib_rms / hist.baseline_vib;
        float temp_drop_ratio = (avg_temp > 0 && hist.baseline_temp > 30.0f)
            ? avg_temp / hist.baseline_temp : 1.0f;

        if (vib_drop_ratio < 0.5f && temp_drop_ratio < 0.85f) {
            spdlog::get("predictor")->info("Auto-detected bearing replacement for pump {}", pump_id);
            hist.temp_values.clear();
            hist.vibration_rms_values.clear();
            hist.timestamps.clear();
            hist.smoothed_temp_rate = 0.0f;
            hist.smoothed_vib_rate = 0.0f;
            hist.health_index = 1.0f;
            hist.last_rul = 365.0f;
            hist.baseline_established = false;
            hist.baseline_temp = 0.0f;
            hist.baseline_vib = 0.0f;
        }
    }

    if (!hist.baseline_established && vib_rms > 0.1f && avg_temp > 20.0f) {
        hist.baseline_vib = vib_rms;
        hist.baseline_temp = avg_temp;
        hist.baseline_established = true;
    }

    if (temp_count > 0 && max_ts > 0) {
        hist.temp_values.push_back(avg_temp);
        hist.timestamps.push_back(max_ts);
        if (hist.temp_values.size() > MAX_HISTORY) {
            hist.temp_values.pop_front();
            hist.timestamps.pop_front();
        }
    }

    if (vib_rms > 0.0f) {
        hist.vibration_rms_values.push_back(vib_rms);
        if (hist.vibration_rms_values.size() > MAX_HISTORY) {
            hist.vibration_rms_values.pop_front();
        }
    }

    float temp_change_rate = 0.0f;
    if (hist.temp_values.size() >= 2) {
        size_t n = hist.temp_values.size();
        float recent_temp = 0.0f;
        size_t recent_count = std::min(n, static_cast<size_t>(10));
        for (size_t i = n - recent_count; i < n; ++i) {
            recent_temp += hist.temp_values[i];
        }
        recent_temp /= static_cast<float>(recent_count);

        size_t older_count = std::min(n - recent_count, static_cast<size_t>(10));
        if (older_count > 0) {
            float older_temp = 0.0f;
            for (size_t i = n - recent_count - older_count; i < n - recent_count; ++i) {
                older_temp += hist.temp_values[i];
            }
            older_temp /= static_cast<float>(older_count);
            temp_change_rate = recent_temp - older_temp;
        }
        hist.smoothed_temp_rate = exponential_smooth(temp_change_rate, hist.smoothed_temp_rate, hist.alpha);
    }

    float vibration_trend = 0.0f;
    if (hist.vibration_rms_values.size() >= 2) {
        size_t n = hist.vibration_rms_values.size();
        float recent_vib = 0.0f;
        size_t recent_count = std::min(n, static_cast<size_t>(10));
        for (size_t i = n - recent_count; i < n; ++i) {
            recent_vib += hist.vibration_rms_values[i];
        }
        recent_vib /= static_cast<float>(recent_count);

        size_t older_count = std::min(n - recent_count, static_cast<size_t>(10));
        if (older_count > 0) {
            float older_vib = 0.0f;
            for (size_t i = n - recent_count - older_count; i < n - recent_count; ++i) {
                older_vib += hist.vibration_rms_values[i];
            }
            older_vib /= static_cast<float>(older_count);
            vibration_trend = recent_vib - older_vib;
        }
        hist.smoothed_vib_rate = exponential_smooth(vibration_trend, hist.smoothed_vib_rate, hist.alpha);
    }

    float temp_degradation = (avg_temp > TEMP_THRESHOLD) ? (avg_temp - TEMP_THRESHOLD) / 40.0f : 0.0f;
    float vib_degradation = (vib_rms > VIB_THRESHOLD) ? (vib_rms - VIB_THRESHOLD) / 6.5f : 0.0f;
    float rate_degradation = 0.0f;
    if (hist.smoothed_temp_rate > 0.0f) rate_degradation += hist.smoothed_temp_rate / 5.0f;
    if (hist.smoothed_vib_rate > 0.0f) rate_degradation += hist.smoothed_vib_rate / 2.0f;

    float total_degradation = std::min(
        0.4f * temp_degradation + 0.35f * vib_degradation + 0.25f * rate_degradation, 1.0f);

    float raw_health = 1.0f - total_degradation;
    hist.health_index = exponential_smooth(raw_health, hist.health_index, hist.beta);
    hist.health_index = std::max(0.0f, std::min(1.0f, hist.health_index));

    float rul = 0.0f;
    if (hist.health_index < 0.01f) {
        rul = 0.0f;
    } else if (hist.health_index > 0.95f) {
        rul = 365.0f;
    } else {
        float degradation_rate = (1.0f - hist.health_index) * 0.01f +
            std::abs(hist.smoothed_temp_rate) * 0.005f +
            std::abs(hist.smoothed_vib_rate) * 0.01f;
        rul = (degradation_rate < 0.0001f) ? 365.0f : hist.health_index / degradation_rate;
        rul = std::min(rul, 365.0f);
    }

    hist.last_rul = exponential_smooth(rul, hist.last_rul, hist.beta);
    hist.last_rul = std::max(0.0f, std::min(365.0f, hist.last_rul));

    result.rul_days = hist.last_rul;
    result.health_index = hist.health_index;
    result.temp_change_rate = hist.smoothed_temp_rate;
    result.vibration_trend = hist.smoothed_vib_rate;

    size_t data_points = std::max(hist.temp_values.size(), hist.vibration_rms_values.size());
    if (data_points < 10) result.confidence = 0.3f;
    else if (data_points < 50) result.confidence = 0.5f;
    else if (data_points < 100) result.confidence = 0.7f;
    else result.confidence = 0.9f;

    if (hist.health_index < 0.3f) result.confidence *= 0.8f;

    return result;
}
