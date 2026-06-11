#include <algorithm>
#include <chrono>
#include <cmath>
#include <spdlog/spdlog.h>

#include "health_scorer.h"

HealthScorer::HealthScorer() {}

HealthScorer::~HealthScorer() { stop(); }

void HealthScorer::start(int interval_ms, HealthRankingCallback callback) {
    callback_ = std::move(callback);
    interval_ms_ = interval_ms;
    running_.store(true);
    scoring_thread_ = std::thread(&HealthScorer::scoring_loop, this);
    spdlog::get("health_scorer")->info("HealthScorer started, interval={}ms", interval_ms_);
}

void HealthScorer::stop() {
    running_.store(false);
    if (scoring_thread_.joinable()) scoring_thread_.join();
}

void HealthScorer::update_pump_data(uint8_t pump_id, float health_index, float rul_days,
                                     uint8_t fault_type, float confidence,
                                     float vibration_trend, float temp_change_rate) {
    std::lock_guard<std::mutex> lock(data_mutex_);
    auto& d = pump_data_[pump_id];
    d.health_index = health_index;
    d.rul_days = rul_days;
    if (fault_type != 0 || confidence > 0.0f) {
        d.last_fault_type = fault_type;
        d.last_confidence = confidence;
    }
    if (vibration_trend != 0.0f) d.vibration_trend = vibration_trend;
    if (temp_change_rate != 0.0f) d.temp_change_rate = temp_change_rate;
    d.vibration_score = compute_vibration_score(health_index, d.vibration_trend);
    d.temperature_score = compute_temperature_score(health_index, d.temp_change_rate);
    d.rul_score = compute_rul_score(rul_days);
    d.fault_probability_score = compute_fault_probability_score(d.last_fault_type, d.last_confidence);
    d.degradation_score = compute_degradation_score(health_index, d.vibration_trend, d.temp_change_rate);
    d.last_update_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count() + multi_pump_compare_.get_ntp_offset_ms();
}

void HealthScorer::feed_sensor_reading(const SensorReading& reading) {
    multi_pump_compare_.feed_reading(reading);
}

int64_t HealthScorer::get_ntp_offset_ms() const {
    return multi_pump_compare_.get_ntp_offset_ms();
}

void HealthScorer::scoring_loop() {
    while (running_.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(interval_ms_));
        if (!running_.load()) break;
        try {
            std::map<uint8_t, int64_t> pump_last_update;
            {
                std::lock_guard<std::mutex> lock(data_mutex_);
                for (const auto& [pid, data] : pump_data_) {
                    pump_last_update[pid] = data.last_update_ms;
                }
            }
            multi_pump_compare_.ntp_sync_check(pump_last_update);

            std::map<uint8_t, float> vib_trends, temp_rates;
            multi_pump_compare_.align_and_compare(vib_trends, temp_rates);

            {
                std::lock_guard<std::mutex> lock(data_mutex_);
                for (auto& [pid, data] : pump_data_) {
                    auto vit = vib_trends.find(pid);
                    if (vit != vib_trends.end() && vit->second > 0.0f) {
                        data.vibration_trend = vit->second;
                        data.vibration_score = compute_vibration_score(data.health_index, data.vibration_trend);
                    }
                    auto tit = temp_rates.find(pid);
                    if (tit != temp_rates.end() && tit->second > 0.0f) {
                        data.temp_change_rate = tit->second;
                        data.temperature_score = compute_temperature_score(data.health_index, data.temp_change_rate);
                    }
                    data.degradation_score = compute_degradation_score(
                        data.health_index, data.vibration_trend, data.temp_change_rate);
                }
            }

            auto ranking = compute_ranking();
            if (callback_) callback_(ranking);
        } catch (const std::exception& e) {
            spdlog::get("health_scorer")->error("Scoring error: {}", e.what());
        }
    }
}

std::vector<HealthScore> HealthScorer::compute_ranking() {
    std::vector<HealthScore> scores;
    std::lock_guard<std::mutex> lock(data_mutex_);

    for (auto& [pid, data] : pump_data_) {
        HealthScore hs;
        hs.pump_id = pid;
        hs.vibration_score = data.vibration_score;
        hs.temperature_score = data.temperature_score;
        hs.rul_score = data.rul_score;
        hs.fault_probability_score = data.fault_probability_score;
        hs.degradation_score = data.degradation_score;
        hs.overall_score = compute_overall_score(data);
        scores.push_back(hs);
    }

    for (int i = 1; i <= 4; ++i) {
        bool found = false;
        for (const auto& s : scores) {
            if (s.pump_id == i) { found = true; break; }
        }
        if (!found) {
            HealthScore hs;
            hs.pump_id = static_cast<uint8_t>(i);
            hs.overall_score = 1.0f;
            hs.vibration_score = 1.0f;
            hs.temperature_score = 1.0f;
            hs.rul_score = 1.0f;
            hs.fault_probability_score = 1.0f;
            hs.degradation_score = 1.0f;
            scores.push_back(hs);
        }
    }

    std::sort(scores.begin(), scores.end(),
              [](const HealthScore& a, const HealthScore& b) {
                  return a.overall_score > b.overall_score;
              });

    for (size_t i = 0; i < scores.size(); ++i) {
        scores[i].rank = static_cast<int>(i) + 1;
    }

    return scores;
}

float HealthScorer::compute_vibration_score(float health_index, float vibration_trend) {
    float base = std::max(0.0f, std::min(1.0f, health_index));
    float trend_penalty = std::max(0.0f, vibration_trend) * 2.0f;
    return std::max(0.0f, std::min(1.0f, base - trend_penalty));
}

float HealthScorer::compute_temperature_score(float health_index, float temp_change_rate) {
    float base = std::max(0.0f, std::min(1.0f, health_index));
    float rate_penalty = std::max(0.0f, temp_change_rate) * 3.0f;
    return std::max(0.0f, std::min(1.0f, base - rate_penalty));
}

float HealthScorer::compute_rul_score(float rul_days) {
    if (rul_days <= 0) return 0.0f;
    if (rul_days >= 365) return 1.0f;
    return std::max(0.0f, std::min(1.0f, rul_days / 365.0f));
}

float HealthScorer::compute_fault_probability_score(uint8_t fault_type, float confidence) {
    if (fault_type == 0) return 1.0f;
    float fault_penalty = 0.0f;
    switch (fault_type) {
        case 1: fault_penalty = 0.3f; break;
        case 2: fault_penalty = 0.35f; break;
        case 3: fault_penalty = 0.25f; break;
        case 4: fault_penalty = 0.2f; break;
        default: fault_penalty = 0.15f; break;
    }
    return std::max(0.0f, std::min(1.0f, 1.0f - fault_penalty * confidence));
}

float HealthScorer::compute_degradation_score(float health_index, float vibration_trend, float temp_change_rate) {
    float hi_score = std::max(0.0f, std::min(1.0f, health_index));
    float degradation_rate = std::abs(vibration_trend) + std::abs(temp_change_rate);
    float rate_penalty = std::min(degradation_rate * 5.0f, 1.0f);
    return std::max(0.0f, std::min(1.0f, hi_score * (1.0f - rate_penalty * 0.5f)));
}

float HealthScorer::compute_overall_score(const PumpHealthData& data) {
    float overall = W_VIBRATION * data.vibration_score
                  + W_TEMPERATURE * data.temperature_score
                  + W_RUL * data.rul_score
                  + W_FAULT_PROB * data.fault_probability_score
                  + W_DEGRADATION * data.degradation_score;
    return std::max(0.0f, std::min(1.0f, overall));
}

std::vector<HealthScore> HealthScorer::get_current_ranking() const {
    std::lock_guard<std::mutex> lock(data_mutex_);
    std::vector<HealthScore> scores;
    for (const auto& [pid, data] : pump_data_) {
        HealthScore hs;
        hs.pump_id = pid;
        hs.vibration_score = data.vibration_score;
        hs.temperature_score = data.temperature_score;
        hs.rul_score = data.rul_score;
        hs.fault_probability_score = data.fault_probability_score;
        hs.degradation_score = data.degradation_score;
        hs.overall_score = std::max(0.0f, std::min(1.0f,
            W_VIBRATION * data.vibration_score
            + W_TEMPERATURE * data.temperature_score
            + W_RUL * data.rul_score
            + W_FAULT_PROB * data.fault_probability_score
            + W_DEGRADATION * data.degradation_score));
        scores.push_back(hs);
    }
    for (int i = 1; i <= 4; ++i) {
        bool found = false;
        for (const auto& s : scores) { if (s.pump_id == i) { found = true; break; } }
        if (!found) {
            HealthScore hs;
            hs.pump_id = static_cast<uint8_t>(i);
            hs.overall_score = 1.0f;
            hs.vibration_score = 1.0f;
            hs.temperature_score = 1.0f;
            hs.rul_score = 1.0f;
            hs.fault_probability_score = 1.0f;
            hs.degradation_score = 1.0f;
            scores.push_back(hs);
        }
    }
    std::sort(scores.begin(), scores.end(),
              [](const HealthScore& a, const HealthScore& b) { return a.overall_score > b.overall_score; });
    for (size_t i = 0; i < scores.size(); ++i) scores[i].rank = static_cast<int>(i) + 1;
    return scores;
}
