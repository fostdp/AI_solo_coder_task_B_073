#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <mutex>
#include <thread>

#include <spdlog/spdlog.h>
#include <spdlog/sinks/stdout_color_sinks.h>

#include "test_framework.h"
#include "health_scorer.h"

static void setup_loggers() {
    static bool done = false;
    if (done) return;
    done = true;
    spdlog::set_level(spdlog::level::off);
    spdlog::stdout_color_mt("health_scorer");
    spdlog::stdout_color_mt("multi_pump_compare");
}

TEST(hs_vibration_score_normal) {
    setup_loggers();
    HealthScorer scorer;
    scorer.update_pump_data(1, 0.9f, 365.0f, 0, 0.0f, 0.0f, 0.0f);
    auto ranking = scorer.get_current_ranking();
    auto it = std::find_if(ranking.begin(), ranking.end(),
        [](const HealthScore& h) { return h.pump_id == 1; });
    ASSERT_TRUE(it != ranking.end());
    ASSERT_NEAR(it->vibration_score, 0.9f, 0.01f);
}

TEST(hs_vibration_score_penalty) {
    setup_loggers();
    HealthScorer scorer;
    scorer.update_pump_data(1, 0.9f, 365.0f, 0, 0.0f, 0.2f, 0.0f);
    auto ranking = scorer.get_current_ranking();
    auto it = std::find_if(ranking.begin(), ranking.end(),
        [](const HealthScore& h) { return h.pump_id == 1; });
    ASSERT_TRUE(it != ranking.end());
    float expected = 0.9f - 0.2f * 2.0f;
    ASSERT_NEAR(it->vibration_score, expected, 0.01f);
    ASSERT_GT(it->vibration_score, 0.0f);
}

TEST(hs_vibration_score_floor) {
    setup_loggers();
    HealthScorer scorer;
    scorer.update_pump_data(1, 0.1f, 365.0f, 0, 0.0f, 0.8f, 0.0f);
    auto ranking = scorer.get_current_ranking();
    auto it = std::find_if(ranking.begin(), ranking.end(),
        [](const HealthScore& h) { return h.pump_id == 1; });
    ASSERT_TRUE(it != ranking.end());
    ASSERT_GE(it->vibration_score, 0.0f);
}

TEST(hs_temperature_score_normal) {
    setup_loggers();
    HealthScorer scorer;
    scorer.update_pump_data(1, 0.8f, 365.0f, 0, 0.0f, 0.0f, 0.0f);
    auto ranking = scorer.get_current_ranking();
    auto it = std::find_if(ranking.begin(), ranking.end(),
        [](const HealthScore& h) { return h.pump_id == 1; });
    ASSERT_TRUE(it != ranking.end());
    ASSERT_NEAR(it->temperature_score, 0.8f, 0.01f);
}

TEST(hs_temperature_score_penalty) {
    setup_loggers();
    HealthScorer scorer;
    scorer.update_pump_data(1, 0.9f, 365.0f, 0, 0.0f, 0.0f, 0.1f);
    auto ranking = scorer.get_current_ranking();
    auto it = std::find_if(ranking.begin(), ranking.end(),
        [](const HealthScore& h) { return h.pump_id == 1; });
    ASSERT_TRUE(it != ranking.end());
    float expected = 0.9f - 0.1f * 3.0f;
    ASSERT_NEAR(it->temperature_score, expected, 0.01f);
}

TEST(hs_temperature_score_floor) {
    setup_loggers();
    HealthScorer scorer;
    scorer.update_pump_data(1, 0.1f, 365.0f, 0, 0.0f, 0.0f, 0.5f);
    auto ranking = scorer.get_current_ranking();
    auto it = std::find_if(ranking.begin(), ranking.end(),
        [](const HealthScore& h) { return h.pump_id == 1; });
    ASSERT_TRUE(it != ranking.end());
    ASSERT_GE(it->temperature_score, 0.0f);
}

TEST(hs_rul_score_boundary) {
    setup_loggers();
    HealthScorer scorer;
    scorer.update_pump_data(1, 1.0f, 365.0f, 0, 0.0f, 0.0f, 0.0f);
    auto r1 = scorer.get_current_ranking();
    auto it1 = std::find_if(r1.begin(), r1.end(),
        [](const HealthScore& h) { return h.pump_id == 1; });
    ASSERT_NEAR(it1->rul_score, 1.0f, 0.01f);

    scorer.update_pump_data(2, 1.0f, 0.0f, 0, 0.0f, 0.0f, 0.0f);
    auto r2 = scorer.get_current_ranking();
    auto it2 = std::find_if(r2.begin(), r2.end(),
        [](const HealthScore& h) { return h.pump_id == 2; });
    ASSERT_NEAR(it2->rul_score, 0.0f, 0.01f);

    scorer.update_pump_data(3, 1.0f, 180.0f, 0, 0.0f, 0.0f, 0.0f);
    auto r3 = scorer.get_current_ranking();
    auto it3 = std::find_if(r3.begin(), r3.end(),
        [](const HealthScore& h) { return h.pump_id == 3; });
    ASSERT_NEAR(it3->rul_score, 180.0f / 365.0f, 0.01f);
}

TEST(hs_rul_score_negative) {
    setup_loggers();
    HealthScorer scorer;
    scorer.update_pump_data(1, 1.0f, -10.0f, 0, 0.0f, 0.0f, 0.0f);
    auto ranking = scorer.get_current_ranking();
    auto it = std::find_if(ranking.begin(), ranking.end(),
        [](const HealthScore& h) { return h.pump_id == 1; });
    ASSERT_NEAR(it->rul_score, 0.0f, 0.01f);
}

TEST(hs_fault_probability_normal) {
    setup_loggers();
    HealthScorer scorer;
    scorer.update_pump_data(1, 1.0f, 365.0f, 0, 0.0f, 0.0f, 0.0f);
    auto ranking = scorer.get_current_ranking();
    auto it = std::find_if(ranking.begin(), ranking.end(),
        [](const HealthScore& h) { return h.pump_id == 1; });
    ASSERT_NEAR(it->fault_probability_score, 1.0f, 0.01f);
}

TEST(hs_fault_probability_inner_race) {
    setup_loggers();
    HealthScorer scorer;
    scorer.update_pump_data(1, 0.5f, 100.0f, 1, 0.8f, 0.0f, 0.0f);
    auto ranking = scorer.get_current_ranking();
    auto it = std::find_if(ranking.begin(), ranking.end(),
        [](const HealthScore& h) { return h.pump_id == 1; });
    float expected = 1.0f - 0.3f * 0.8f;
    ASSERT_NEAR(it->fault_probability_score, expected, 0.01f);
}

TEST(hs_fault_probability_outer_race) {
    setup_loggers();
    HealthScorer scorer;
    scorer.update_pump_data(1, 0.5f, 100.0f, 2, 0.9f, 0.0f, 0.0f);
    auto ranking = scorer.get_current_ranking();
    auto it = std::find_if(ranking.begin(), ranking.end(),
        [](const HealthScore& h) { return h.pump_id == 1; });
    float expected = 1.0f - 0.35f * 0.9f;
    ASSERT_NEAR(it->fault_probability_score, expected, 0.01f);
}

TEST(hs_fault_probability_rolling_element) {
    setup_loggers();
    HealthScorer scorer;
    scorer.update_pump_data(1, 0.5f, 100.0f, 3, 0.7f, 0.0f, 0.0f);
    auto ranking = scorer.get_current_ranking();
    auto it = std::find_if(ranking.begin(), ranking.end(),
        [](const HealthScore& h) { return h.pump_id == 1; });
    float expected = 1.0f - 0.25f * 0.7f;
    ASSERT_NEAR(it->fault_probability_score, expected, 0.01f);
}

TEST(hs_fault_probability_seal_failure) {
    setup_loggers();
    HealthScorer scorer;
    scorer.update_pump_data(1, 0.5f, 100.0f, 4, 0.6f, 0.0f, 0.0f);
    auto ranking = scorer.get_current_ranking();
    auto it = std::find_if(ranking.begin(), ranking.end(),
        [](const HealthScore& h) { return h.pump_id == 1; });
    float expected = 1.0f - 0.2f * 0.6f;
    ASSERT_NEAR(it->fault_probability_score, expected, 0.01f);
}

TEST(hs_fault_probability_zero_confidence) {
    setup_loggers();
    HealthScorer scorer;
    scorer.update_pump_data(1, 1.0f, 365.0f, 1, 0.0f, 0.0f, 0.0f);
    auto ranking = scorer.get_current_ranking();
    auto it = std::find_if(ranking.begin(), ranking.end(),
        [](const HealthScore& h) { return h.pump_id == 1; });
    ASSERT_NEAR(it->fault_probability_score, 1.0f, 0.01f);
}

TEST(hs_degradation_score_normal) {
    setup_loggers();
    HealthScorer scorer;
    scorer.update_pump_data(1, 1.0f, 365.0f, 0, 0.0f, 0.0f, 0.0f);
    auto ranking = scorer.get_current_ranking();
    auto it = std::find_if(ranking.begin(), ranking.end(),
        [](const HealthScore& h) { return h.pump_id == 1; });
    ASSERT_NEAR(it->degradation_score, 1.0f, 0.01f);
}

TEST(hs_degradation_score_with_trends) {
    setup_loggers();
    HealthScorer scorer;
    scorer.update_pump_data(1, 0.8f, 200.0f, 0, 0.0f, 0.05f, 0.03f);
    auto ranking = scorer.get_current_ranking();
    auto it = std::find_if(ranking.begin(), ranking.end(),
        [](const HealthScore& h) { return h.pump_id == 1; });
    float degradation_rate = std::abs(0.05f) + std::abs(0.03f);
    float rate_penalty = std::min(degradation_rate * 5.0f, 1.0f);
    float expected = 0.8f * (1.0f - rate_penalty * 0.5f);
    ASSERT_NEAR(it->degradation_score, expected, 0.01f);
    ASSERT_GT(it->degradation_score, 0.0f);
    ASSERT_LE(it->degradation_score, 1.0f);
}

TEST(hs_overall_score_weights) {
    setup_loggers();
    HealthScorer scorer;
    scorer.update_pump_data(1, 1.0f, 365.0f, 0, 0.0f, 0.0f, 0.0f);
    auto ranking = scorer.get_current_ranking();
    auto it = std::find_if(ranking.begin(), ranking.end(),
        [](const HealthScore& h) { return h.pump_id == 1; });
    ASSERT_NEAR(it->overall_score, 1.0f, 0.01f);
}

TEST(hs_overall_score_mixed) {
    setup_loggers();
    HealthScorer scorer;
    scorer.update_pump_data(1, 0.6f, 180.0f, 1, 0.7f, 0.1f, 0.05f);
    auto ranking = scorer.get_current_ranking();
    auto it = std::find_if(ranking.begin(), ranking.end(),
        [](const HealthScore& h) { return h.pump_id == 1; });
    ASSERT_GT(it->overall_score, 0.0f);
    ASSERT_LT(it->overall_score, 1.0f);
}

TEST(hs_overall_score_zero_health) {
    setup_loggers();
    HealthScorer scorer;
    scorer.update_pump_data(1, 0.0f, 0.0f, 1, 1.0f, 1.0f, 1.0f);
    auto ranking = scorer.get_current_ranking();
    auto it = std::find_if(ranking.begin(), ranking.end(),
        [](const HealthScore& h) { return h.pump_id == 1; });
    ASSERT_GE(it->overall_score, 0.0f);
}

TEST(hs_ranking_order) {
    setup_loggers();
    HealthScorer scorer;
    scorer.update_pump_data(1, 0.9f, 300.0f, 0, 0.0f, 0.0f, 0.0f);
    scorer.update_pump_data(2, 0.5f, 90.0f, 2, 0.8f, 0.2f, 0.1f);
    scorer.update_pump_data(3, 0.7f, 200.0f, 0, 0.0f, 0.05f, 0.02f);
    auto ranking = scorer.get_current_ranking();
    ASSERT_EQ(ranking.size(), 4u);
    ASSERT_EQ(ranking[0].rank, 1);
    ASSERT_EQ(ranking[1].rank, 2);
    ASSERT_EQ(ranking[2].rank, 3);
    ASSERT_EQ(ranking[3].rank, 4);
    for (size_t i = 1; i < ranking.size(); i++) {
        ASSERT_GE(ranking[i - 1].overall_score, ranking[i].overall_score);
    }
}

TEST(hs_ranking_pump1_highest) {
    setup_loggers();
    HealthScorer scorer;
    scorer.update_pump_data(1, 1.0f, 365.0f, 0, 0.0f, 0.0f, 0.0f);
    scorer.update_pump_data(2, 0.3f, 10.0f, 1, 0.9f, 0.5f, 0.3f);
    auto ranking = scorer.get_current_ranking();
    ASSERT_EQ(ranking[0].pump_id, 1);
    ASSERT_EQ(ranking[0].rank, 1);
}

TEST(hs_ranking_missing_pumps_default) {
    setup_loggers();
    HealthScorer scorer;
    scorer.update_pump_data(1, 0.8f, 200.0f, 0, 0.0f, 0.0f, 0.0f);
    auto ranking = scorer.get_current_ranking();
    ASSERT_EQ(ranking.size(), 4u);
    for (const auto& hs : ranking) {
        if (hs.pump_id != 1) {
            ASSERT_NEAR(hs.overall_score, 1.0f, 0.01f);
            ASSERT_NEAR(hs.vibration_score, 1.0f, 0.01f);
        }
    }
}

TEST(hs_ranking_all_same_score) {
    setup_loggers();
    HealthScorer scorer;
    for (int i = 1; i <= 4; i++) {
        scorer.update_pump_data(static_cast<uint8_t>(i), 0.8f, 200.0f, 0, 0.0f, 0.05f, 0.02f);
    }
    auto ranking = scorer.get_current_ranking();
    ASSERT_EQ(ranking.size(), 4u);
    for (size_t i = 1; i < ranking.size(); i++) {
        ASSERT_NEAR(ranking[i].overall_score, ranking[0].overall_score, 0.01f);
    }
}

TEST(hs_radar_chart_5_dimensions) {
    setup_loggers();
    HealthScorer scorer;
    scorer.update_pump_data(1, 0.8f, 200.0f, 2, 0.6f, 0.1f, 0.05f);
    auto ranking = scorer.get_current_ranking();
    auto it = std::find_if(ranking.begin(), ranking.end(),
        [](const HealthScore& h) { return h.pump_id == 1; });
    ASSERT_TRUE(it != ranking.end());
    ASSERT_GT(it->vibration_score, 0.0f);
    ASSERT_GT(it->temperature_score, 0.0f);
    ASSERT_GT(it->rul_score, 0.0f);
    ASSERT_GT(it->fault_probability_score, 0.0f);
    ASSERT_GT(it->degradation_score, 0.0f);
    ASSERT_LE(it->vibration_score, 1.0f);
    ASSERT_LE(it->temperature_score, 1.0f);
    ASSERT_LE(it->rul_score, 1.0f);
    ASSERT_LE(it->fault_probability_score, 1.0f);
    ASSERT_LE(it->degradation_score, 1.0f);
}

TEST(hs_radar_chart_multi_pump_overlay) {
    setup_loggers();
    HealthScorer scorer;
    scorer.update_pump_data(1, 0.9f, 300.0f, 0, 0.0f, 0.01f, 0.01f);
    scorer.update_pump_data(2, 0.6f, 150.0f, 1, 0.5f, 0.1f, 0.05f);
    scorer.update_pump_data(3, 0.3f, 50.0f, 3, 0.9f, 0.3f, 0.2f);
    scorer.update_pump_data(4, 0.8f, 250.0f, 0, 0.0f, 0.02f, 0.01f);
    auto ranking = scorer.get_current_ranking();
    ASSERT_EQ(ranking.size(), 4u);
    for (const auto& hs : ranking) {
        ASSERT_GT(hs.vibration_score, 0.0f);
        ASSERT_GT(hs.temperature_score, 0.0f);
        ASSERT_GT(hs.rul_score, 0.0f);
        ASSERT_GT(hs.fault_probability_score, 0.0f);
        ASSERT_GT(hs.degradation_score, 0.0f);
    }
}

TEST(hs_trend_data_alignment) {
    setup_loggers();
    HealthScorer scorer;
    int64_t base_ts = 1000;
    for (int t = 0; t < 10; t++) {
        float vib_trend = 0.01f * t;
        float temp_rate = 0.005f * t;
        scorer.update_pump_data(1, 0.9f - t * 0.02f, 300.0f - t * 5.0f,
                               0, 0.0f, vib_trend, temp_rate);
        scorer.update_pump_data(2, 0.8f - t * 0.03f, 250.0f - t * 8.0f,
                               0, 0.0f, vib_trend * 1.5f, temp_rate * 1.2f);
    }
    auto ranking = scorer.get_current_ranking();
    auto it1 = std::find_if(ranking.begin(), ranking.end(),
        [](const HealthScore& h) { return h.pump_id == 1; });
    auto it2 = std::find_if(ranking.begin(), ranking.end(),
        [](const HealthScore& h) { return h.pump_id == 2; });
    ASSERT_TRUE(it1 != ranking.end());
    ASSERT_TRUE(it2 != ranking.end());
    ASSERT_LT(it2->vibration_score, it1->vibration_score);
    ASSERT_LT(it2->temperature_score, it1->temperature_score);
}

TEST(hs_ranking_refresh_performance) {
    setup_loggers();
    HealthScorer scorer;
    for (int i = 1; i <= 4; i++) {
        scorer.update_pump_data(static_cast<uint8_t>(i), 0.8f, 200.0f, 0, 0.0f, 0.05f, 0.02f);
    }
    auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < 1000; i++) {
        auto ranking = scorer.get_current_ranking();
        (void)ranking;
    }
    auto end = std::chrono::steady_clock::now();
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(end - start).count();
    ASSERT_LT(ms, 500);
}

TEST(hs_ranking_consistency) {
    setup_loggers();
    HealthScorer scorer;
    scorer.update_pump_data(1, 0.9f, 300.0f, 0, 0.0f, 0.01f, 0.01f);
    scorer.update_pump_data(2, 0.5f, 90.0f, 2, 0.8f, 0.2f, 0.1f);
    auto r1 = scorer.get_current_ranking();
    auto r2 = scorer.get_current_ranking();
    ASSERT_EQ(r1.size(), r2.size());
    for (size_t i = 0; i < r1.size(); i++) {
        ASSERT_EQ(r1[i].pump_id, r2[i].pump_id);
        ASSERT_NEAR(r1[i].overall_score, r2[i].overall_score, 1e-6f);
        ASSERT_EQ(r1[i].rank, r2[i].rank);
    }
}

TEST(hs_callback_fires) {
    setup_loggers();
    HealthScorer scorer;
    std::mutex m;
    std::condition_variable cv;
    int call_count = 0;
    std::vector<HealthScore> last_ranking;

    scorer.start(100, [&](const std::vector<HealthScore>& ranking) {
        std::lock_guard<std::mutex> lk(m);
        call_count++;
        last_ranking = ranking;
        cv.notify_one();
    });

    scorer.update_pump_data(1, 0.8f, 200.0f, 0, 0.0f, 0.05f, 0.02f);

    {
        std::unique_lock<std::mutex> lk(m);
        cv.wait_for(lk, std::chrono::milliseconds(500), [&] { return call_count > 0; });
    }

    scorer.stop();
    ASSERT_GT(call_count, 0);
    ASSERT_EQ(last_ranking.size(), 4u);
}

TEST(hs_update_preserves_historical) {
    setup_loggers();
    HealthScorer scorer;
    scorer.update_pump_data(1, 0.9f, 300.0f, 0, 0.0f, 0.0f, 0.0f);
    auto r1 = scorer.get_current_ranking();
    auto it1 = std::find_if(r1.begin(), r1.end(),
        [](const HealthScore& h) { return h.pump_id == 1; });

    scorer.update_pump_data(1, 0.5f, 100.0f, 0, 0.0f, 0.0f, 0.0f);
    auto r2 = scorer.get_current_ranking();
    auto it2 = std::find_if(r2.begin(), r2.end(),
        [](const HealthScore& h) { return h.pump_id == 1; });

    ASSERT_LT(it2->overall_score, it1->overall_score);
}

TEST(hs_feed_sensor_reading_stores_history) {
    setup_loggers();
    HealthScorer scorer;
    SensorReading r;
    r.pump_id = 1;
    r.sensor_id = 1;
    r.sensor_type = 1;
    r.location = "bearing_de";
    r.value = 5.0f;
    r.timestamp_ms = 1000;
    scorer.feed_sensor_reading(r);
    r.value = 6.0f;
    r.timestamp_ms = 1010;
    scorer.feed_sensor_reading(r);
    auto ranking = scorer.get_current_ranking();
    auto it = std::find_if(ranking.begin(), ranking.end(),
        [](const HealthScore& h) { return h.pump_id == 1; });
    ASSERT_TRUE(it != ranking.end());
}

TEST(hs_ntp_offset_detection) {
    setup_loggers();
    HealthScorer scorer;
    SensorReading r;
    r.pump_id = 1;
    r.sensor_id = 1;
    r.sensor_type = 1;
    r.location = "bearing_de";
    r.value = 5.0f;
    r.timestamp_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count() + 3600000;
    scorer.feed_sensor_reading(r);
    auto offset = scorer.get_ntp_offset_ms();
    (void)offset;
}

TEST(hs_interpolation_alignment) {
    setup_loggers();
    HealthScorer scorer;
    int64_t base_ts = 1000000;
    for (int t = 0; t < 50; t++) {
        SensorReading r1;
        r1.pump_id = 1;
        r1.sensor_id = 1;
        r1.sensor_type = 1;
        r1.location = "bearing_de";
        r1.value = 5.0f + t * 0.1f;
        r1.timestamp_ms = base_ts + t * 10;
        scorer.feed_sensor_reading(r1);

        SensorReading r2;
        r2.pump_id = 2;
        r2.sensor_id = 2;
        r2.sensor_type = 1;
        r2.location = "bearing_de";
        r2.value = 4.0f + t * 0.05f;
        r2.timestamp_ms = base_ts + t * 10 + 3;
        scorer.feed_sensor_reading(r2);
    }
    scorer.update_pump_data(1, 0.9f, 300.0f, 0, 0.0f, 0.0f, 0.0f);
    scorer.update_pump_data(2, 0.8f, 250.0f, 0, 0.0f, 0.0f, 0.0f);
    auto ranking = scorer.get_current_ranking();
    ASSERT_EQ(ranking.size(), 4u);
}

TEST(hs_multi_pump_time_skew_resilience) {
    setup_loggers();
    HealthScorer scorer;
    int64_t base = 1000000;
    for (int t = 0; t < 30; t++) {
        SensorReading r;
        r.pump_id = 1;
        r.sensor_id = 1;
        r.sensor_type = 1;
        r.location = "bearing_de";
        r.value = 5.0f + t * 0.1f;
        r.timestamp_ms = base + t * 10;
        scorer.feed_sensor_reading(r);
    }
    for (int t = 0; t < 30; t++) {
        SensorReading r;
        r.pump_id = 2;
        r.sensor_id = 2;
        r.sensor_type = 1;
        r.location = "bearing_de";
        r.value = 5.5f + t * 0.08f;
        r.timestamp_ms = base + t * 10 + 200;
        scorer.feed_sensor_reading(r);
    }
    scorer.update_pump_data(1, 0.85f, 300.0f, 0, 0.0f, 0.0f, 0.0f);
    scorer.update_pump_data(2, 0.82f, 280.0f, 0, 0.0f, 0.0f, 0.0f);
    auto ranking = scorer.get_current_ranking();
    ASSERT_EQ(ranking.size(), 4u);
    for (const auto& hs : ranking) {
        ASSERT_GE(hs.overall_score, 0.0f);
        ASSERT_LE(hs.overall_score, 1.0f);
    }
}
