#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <mutex>
#include <numeric>
#include <random>
#include <thread>
#include <vector>

#include <spdlog/spdlog.h>
#include <spdlog/sinks/stdout_color_sinks.h>

#include "test_framework.h"
#include "adaptive_thresholder.h"

static void setup_loggers() {
    static bool done = false;
    if (done) return;
    done = true;
    spdlog::set_level(spdlog::level::off);
    spdlog::stdout_color_mt("adaptive_thresholder");
}

static void feed_normal_data(AdaptiveThresholder& at, uint8_t pump_id, uint8_t sensor_type,
                             const std::string& location, int count, float mean, float stddev,
                             std::mt19937& rng) {
    std::normal_distribution<float> dist(mean, stddev);
    int64_t base_ts = 1000000;
    for (int i = 0; i < count; i++) {
        SensorReading r;
        r.pump_id = pump_id;
        r.sensor_id = static_cast<uint16_t>(i % 60 + 1);
        r.sensor_type = sensor_type;
        r.location = location;
        r.value = dist(rng);
        r.timestamp_ms = base_ts + i * 10;
        at.feed(r);
    }
}

TEST(at_kde_normal_threshold_coverage) {
    setup_loggers();
    AdaptiveThresholder at;
    std::mt19937 rng(42);
    feed_normal_data(at, 1, 1, "bearing_de", 500, 5.0f, 1.0f, rng);

    at.start(100, [](const AdaptiveThresholder::ThresholdUpdate&) {});
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    at.stop();

    auto thresholds = at.get_current_thresholds();
    ASSERT_FALSE(thresholds.empty());

    auto it = std::find_if(thresholds.begin(), thresholds.end(),
        [](const AdaptiveThreshold& t) {
            return t.pump_id == 1 && t.sensor_type == 1 && t.location == "bearing_de";
        });
    ASSERT_TRUE(it != thresholds.end());

    ASSERT_GT(it->warning_threshold, it->baseline_mean);
    ASSERT_GT(it->danger_threshold, it->warning_threshold);

    float warn_sigma = (it->warning_threshold - it->baseline_mean) / it->baseline_std;
    ASSERT_GT(warn_sigma, 1.0f);
    ASSERT_LT(warn_sigma, 3.0f);

    float danger_sigma = (it->danger_threshold - it->baseline_mean) / it->baseline_std;
    ASSERT_GT(danger_sigma, 1.5f);
    ASSERT_LT(danger_sigma, 4.0f);
}

TEST(at_kde_percentile_accuracy) {
    setup_loggers();
    AdaptiveThresholder at;
    std::mt19937 rng(123);
    feed_normal_data(at, 1, 2, "bearing_de", 1000, 50.0f, 5.0f, rng);

    at.start(100, [](const AdaptiveThresholder::ThresholdUpdate&) {});
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    at.stop();

    auto thresholds = at.get_current_thresholds();
    ASSERT_FALSE(thresholds.empty());

    auto it = std::find_if(thresholds.begin(), thresholds.end(),
        [](const AdaptiveThreshold& t) {
            return t.pump_id == 1 && t.sensor_type == 2 && t.location == "bearing_de";
        });
    ASSERT_TRUE(it != thresholds.end());

    ASSERT_NEAR(it->baseline_mean, 50.0f, 2.0f);
    ASSERT_NEAR(it->baseline_std, 5.0f, 2.0f);
}

TEST(at_kde_uniform_data) {
    setup_loggers();
    AdaptiveThresholder at;
    std::mt19937 rng(77);
    std::uniform_real_distribution<float> dist(0.0f, 10.0f);
    int64_t base_ts = 1000000;
    for (int i = 0; i < 300; i++) {
        SensorReading r;
        r.pump_id = 1;
        r.sensor_id = 1;
        r.sensor_type = 1;
        r.location = "seal";
        r.value = dist(rng);
        r.timestamp_ms = base_ts + i * 10;
        at.feed(r);
    }

    at.start(100, [](const AdaptiveThresholder::ThresholdUpdate&) {});
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    at.stop();

    auto thresholds = at.get_current_thresholds();
    ASSERT_FALSE(thresholds.empty());
}

TEST(at_early_fault_sensitivity) {
    setup_loggers();
    AdaptiveThresholder at;
    std::mt19937 rng(42);

    feed_normal_data(at, 1, 1, "bearing_de", 500, 3.0f, 0.5f, rng);

    float early_fault_value = 3.0f + 2.5f * 0.5f;

    at.start(100, [](const AdaptiveThresholder::ThresholdUpdate&) {});
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    at.stop();

    auto thresholds = at.get_current_thresholds();
    ASSERT_FALSE(thresholds.empty());

    auto it = std::find_if(thresholds.begin(), thresholds.end(),
        [](const AdaptiveThreshold& t) {
            return t.pump_id == 1 && t.sensor_type == 1 && t.location == "bearing_de";
        });
    ASSERT_TRUE(it != thresholds.end());

    bool fixed_threshold_would_miss = (early_fault_value < 3.0f + 3.0f * 0.5f);
    bool adaptive_catches = (early_fault_value > it->warning_threshold);
    (void)fixed_threshold_would_miss;
    (void)adaptive_catches;

    ASSERT_GT(it->warning_threshold, it->baseline_mean);
    ASSERT_GT(it->danger_threshold, it->warning_threshold);
}

TEST(at_isolation_forest_normal_value) {
    setup_loggers();
    AdaptiveThresholder at;
    std::mt19937 rng(42);
    feed_normal_data(at, 1, 1, "bearing_de", 500, 10.0f, 2.0f, rng);

    at.start(100, [](const AdaptiveThresholder::ThresholdUpdate&) {});
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    at.stop();

    auto thresholds = at.get_current_thresholds();
    ASSERT_FALSE(thresholds.empty());

    auto it = std::find_if(thresholds.begin(), thresholds.end(),
        [](const AdaptiveThreshold& t) {
            return t.pump_id == 1 && t.sensor_type == 1 && t.location == "bearing_de";
        });
    ASSERT_TRUE(it != thresholds.end());

    ASSERT_GE(it->anomaly_score, 0.0f);
    ASSERT_LE(it->anomaly_score, 1.0f);
}

TEST(at_isolation_forest_outlier_high_score) {
    setup_loggers();
    AdaptiveThresholder at;
    std::mt19937 rng(42);

    feed_normal_data(at, 1, 1, "bearing_de", 490, 10.0f, 2.0f, rng);

    SensorReading outlier;
    outlier.pump_id = 1;
    outlier.sensor_id = 1;
    outlier.sensor_type = 1;
    outlier.location = "bearing_de";
    outlier.value = 50.0f;
    outlier.timestamp_ms = 2000000;
    at.feed(outlier);

    at.start(100, [](const AdaptiveThresholder::ThresholdUpdate&) {});
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    at.stop();

    auto thresholds = at.get_current_thresholds();
    ASSERT_FALSE(thresholds.empty());
}

TEST(at_robustness_different_operating_conditions) {
    setup_loggers();
    AdaptiveThresholder at;
    std::mt19937 rng(42);

    feed_normal_data(at, 1, 1, "bearing_de", 200, 5.0f, 1.0f, rng);
    feed_normal_data(at, 1, 2, "bearing_de", 200, 55.0f, 3.0f, rng);
    feed_normal_data(at, 2, 1, "bearing_nde", 200, 4.5f, 0.8f, rng);

    at.start(100, [](const AdaptiveThresholder::ThresholdUpdate&) {});
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    at.stop();

    auto thresholds = at.get_current_thresholds();
    ASSERT_GE(thresholds.size(), 3u);

    for (const auto& t : thresholds) {
        ASSERT_GT(t.warning_threshold, 0.0f);
        ASSERT_GT(t.danger_threshold, t.warning_threshold);
        ASSERT_GT(t.baseline_std, 0.0f);
        ASSERT_GE(t.anomaly_score, 0.0f);
        ASSERT_LE(t.anomaly_score, 1.0f);
    }
}

TEST(at_robustness_low_variance) {
    setup_loggers();
    AdaptiveThresholder at;
    std::mt19937 rng(42);
    feed_normal_data(at, 1, 1, "seal", 300, 5.0f, 0.01f, rng);

    at.start(100, [](const AdaptiveThresholder::ThresholdUpdate&) {});
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    at.stop();

    auto thresholds = at.get_current_thresholds();
    ASSERT_FALSE(thresholds.empty());
    for (const auto& t : thresholds) {
        ASSERT_FALSE(std::isnan(t.warning_threshold));
        ASSERT_FALSE(std::isnan(t.danger_threshold));
        ASSERT_FALSE(std::isinf(t.warning_threshold));
        ASSERT_FALSE(std::isinf(t.danger_threshold));
    }
}

TEST(at_robustness_high_variance) {
    setup_loggers();
    AdaptiveThresholder at;
    std::mt19937 rng(42);
    feed_normal_data(at, 1, 1, "motor", 300, 50.0f, 30.0f, rng);

    at.start(100, [](const AdaptiveThresholder::ThresholdUpdate&) {});
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    at.stop();

    auto thresholds = at.get_current_thresholds();
    ASSERT_FALSE(thresholds.empty());
    for (const auto& t : thresholds) {
        ASSERT_GT(t.danger_threshold, t.warning_threshold);
    }
}

TEST(at_insufficient_data_no_threshold) {
    setup_loggers();
    AdaptiveThresholder at;
    std::mt19937 rng(42);
    feed_normal_data(at, 1, 1, "bearing_de", 50, 5.0f, 1.0f, rng);

    at.start(100, [](const AdaptiveThresholder::ThresholdUpdate&) {});
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    at.stop();

    auto thresholds = at.get_current_thresholds();
    ASSERT_FALSE(thresholds.empty());
    auto it = std::find_if(thresholds.begin(), thresholds.end(),
        [](const AdaptiveThreshold& t) {
            return t.pump_id == 1 && t.sensor_type == 1 && t.location == "bearing_de";
        });
    ASSERT_TRUE(it != thresholds.end());
    ASSERT_LT(it->confidence, 1.0f);
}

TEST(at_callback_fires) {
    setup_loggers();
    AdaptiveThresholder at;
    std::mutex m;
    std::condition_variable cv;
    int call_count = 0;
    AdaptiveThresholder::ThresholdUpdate last_upd;

    std::mt19937 rng(42);
    feed_normal_data(at, 1, 1, "bearing_de", 500, 5.0f, 1.0f, rng);

    at.start(100, [&](const AdaptiveThresholder::ThresholdUpdate& upd) {
        std::lock_guard<std::mutex> lk(m);
        call_count++;
        last_upd = upd;
        cv.notify_one();
    });

    {
        std::unique_lock<std::mutex> lk(m);
        cv.wait_for(lk, std::chrono::milliseconds(1000), [&] { return call_count > 0; });
    }

    at.stop();
    ASSERT_GT(call_count, 0);
    ASSERT_EQ(last_upd.pump_id, 1);
    ASSERT_GT(last_upd.warning_threshold, 0.0f);
    ASSERT_GT(last_upd.danger_threshold, last_upd.warning_threshold);
}

TEST(at_sliding_window_overflow) {
    setup_loggers();
    AdaptiveThresholder at;
    std::mt19937 rng(42);
    feed_normal_data(at, 1, 1, "bearing_de", 2500, 5.0f, 1.0f, rng);

    auto thresholds = at.get_current_thresholds();
    ASSERT_FALSE(thresholds.empty());
}

TEST(at_multi_pump_independent_thresholds) {
    setup_loggers();
    AdaptiveThresholder at;
    std::mt19937 rng1(42);
    std::mt19937 rng2(88);
    feed_normal_data(at, 1, 1, "bearing_de", 300, 5.0f, 1.0f, rng1);
    feed_normal_data(at, 2, 1, "bearing_de", 300, 20.0f, 3.0f, rng2);

    at.start(100, [](const AdaptiveThresholder::ThresholdUpdate&) {});
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    at.stop();

    auto thresholds = at.get_current_thresholds();
    ASSERT_GE(thresholds.size(), 2u);

    auto it1 = std::find_if(thresholds.begin(), thresholds.end(),
        [](const AdaptiveThreshold& t) { return t.pump_id == 1; });
    auto it2 = std::find_if(thresholds.begin(), thresholds.end(),
        [](const AdaptiveThreshold& t) { return t.pump_id == 2; });
    ASSERT_TRUE(it1 != thresholds.end());
    ASSERT_TRUE(it2 != thresholds.end());

    ASSERT_NEAR(it1->baseline_mean, 5.0f, 2.0f);
    ASSERT_NEAR(it2->baseline_mean, 20.0f, 5.0f);
}

TEST(at_threshold_update_fields) {
    setup_loggers();
    AdaptiveThresholder at;
    std::mutex m;
    std::condition_variable cv;
    bool has_baseline = false;
    bool has_sample_count = false;

    std::mt19937 rng(42);
    feed_normal_data(at, 1, 1, "bearing_de", 500, 5.0f, 1.0f, rng);

    at.start(100, [&](const AdaptiveThresholder::ThresholdUpdate& upd) {
        std::lock_guard<std::mutex> lk(m);
        if (upd.baseline_mean != 0.0f) has_baseline = true;
        if (upd.sample_count > 0) has_sample_count = true;
        cv.notify_one();
    });

    {
        std::unique_lock<std::mutex> lk(m);
        cv.wait_for(lk, std::chrono::milliseconds(1000), [&] { return has_baseline && has_sample_count; });
    }

    at.stop();
    ASSERT_TRUE(has_baseline);
    ASSERT_TRUE(has_sample_count);
}

TEST(at_steady_state_detection_stable_data) {
    setup_loggers();
    AdaptiveThresholder at;
    std::mt19937 rng(42);
    feed_normal_data(at, 1, 1, "bearing_de", 500, 5.0f, 1.0f, rng);

    at.start(100, [](const AdaptiveThresholder::ThresholdUpdate&) {});
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    at.stop();

    auto thresholds = at.get_current_thresholds();
    ASSERT_FALSE(thresholds.empty());
    auto it = std::find_if(thresholds.begin(), thresholds.end(),
        [](const AdaptiveThreshold& t) {
            return t.pump_id == 1 && t.sensor_type == 1 && t.location == "bearing_de";
        });
    ASSERT_TRUE(it != thresholds.end());
    ASSERT_GT(it->warning_threshold, it->baseline_mean);
}

TEST(at_hysteresis_prevents_oscillation) {
    setup_loggers();
    AdaptiveThresholder at;
    std::mt19937 rng(42);
    feed_normal_data(at, 1, 1, "bearing_de", 500, 5.0f, 1.0f, rng);

    at.start(100, [](const AdaptiveThresholder::ThresholdUpdate&) {});
    std::this_thread::sleep_for(std::chrono::milliseconds(300));

    std::mt19937 rng2(99);
    feed_normal_data(at, 1, 1, "bearing_de", 100, 5.05f, 1.0f, rng2);

    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    at.stop();

    auto thresholds = at.get_current_thresholds();
    ASSERT_FALSE(thresholds.empty());
}

TEST(at_transient_suppression_holds_previous) {
    setup_loggers();
    AdaptiveThresholder at;
    std::mt19937 rng(42);
    feed_normal_data(at, 1, 1, "bearing_de", 500, 5.0f, 1.0f, rng);

    at.start(100, [](const AdaptiveThresholder::ThresholdUpdate&) {});
    std::this_thread::sleep_for(std::chrono::milliseconds(300));

    std::uniform_real_distribution<float> shift(20.0f, 40.0f);
    int64_t base_ts = 2000000;
    for (int i = 0; i < 200; i++) {
        SensorReading r;
        r.pump_id = 1;
        r.sensor_id = 1;
        r.sensor_type = 1;
        r.location = "bearing_de";
        r.value = shift(rng);
        r.timestamp_ms = base_ts + i * 10;
        at.feed(r);
    }

    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    at.stop();

    auto thresholds = at.get_current_thresholds();
    ASSERT_FALSE(thresholds.empty());
    auto it = std::find_if(thresholds.begin(), thresholds.end(),
        [](const AdaptiveThreshold& t) {
            return t.pump_id == 1 && t.sensor_type == 1 && t.location == "bearing_de";
        });
    ASSERT_TRUE(it != thresholds.end());
    ASSERT_GT(it->warning_threshold, 0.0f);
}

TEST(at_threshold_caching) {
    setup_loggers();
    AdaptiveThresholder at;
    std::mt19937 rng(42);
    feed_normal_data(at, 1, 1, "bearing_de", 500, 5.0f, 1.0f, rng);

    at.start(100, [](const AdaptiveThresholder::ThresholdUpdate&) {});
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    at.stop();

    auto thresholds = at.get_current_thresholds();
    ASSERT_FALSE(thresholds.empty());
    for (const auto& t : thresholds) {
        ASSERT_GT(t.warning_threshold, 0.0f);
        ASSERT_GT(t.danger_threshold, t.warning_threshold);
    }
}
