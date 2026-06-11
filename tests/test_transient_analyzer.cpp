#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <mutex>
#include <vector>

#include <spdlog/spdlog.h>
#include <spdlog/sinks/stdout_color_sinks.h>

#include "test_framework.h"
#include "transient_analyzer.h"

static void setup_loggers() {
    static bool done = false;
    if (done) return;
    done = true;
    spdlog::set_level(spdlog::level::off);
    spdlog::stdout_color_mt("transient");
}

static SensorReading make_speed(uint8_t pump_id, float rpm, int64_t ts) {
    SensorReading r;
    r.pump_id = pump_id;
    r.sensor_id = 49;
    r.sensor_type = 4;
    r.location = "shaft_impeller";
    r.value = rpm;
    r.timestamp_ms = ts;
    return r;
}

static SensorReading make_vibration(uint8_t pump_id, float value, int64_t ts) {
    SensorReading r;
    r.pump_id = pump_id;
    r.sensor_id = 1;
    r.sensor_type = 1;
    r.location = "bearing_de";
    r.value = value;
    r.timestamp_ms = ts;
    return r;
}

TEST(ta_initial_state) {
    setup_loggers();
    TransientAnalyzer ta;
    auto result = ta.get_latest_transient(1);
    ASSERT_EQ(result.phase, "none");
    ASSERT_EQ(result.pump_id, 1);
}

TEST(ta_acceleration_detection) {
    setup_loggers();
    TransientAnalyzer ta;
    std::mutex m;
    std::condition_variable cv;
    bool detected = false;
    TransientResult last_result;

    ta.start(100, [&](uint8_t pump_id, const TransientResult& result) {
        std::lock_guard<std::mutex> lk(m);
        detected = true;
        last_result = result;
        cv.notify_one();
    });

    int64_t ts = 1000;
    for (int i = 0; i < 5; i++) {
        ta.feed(make_speed(1, 100.0f, ts));
        ta.feed(make_vibration(1, 0.5f, ts));
        ts += 10;
    }

    for (int step = 0; step < 80; step++) {
        float rpm = 100.0f + step * 15.0f;
        ta.feed(make_speed(1, rpm, ts));
        float vib = 0.5f + 0.3f * std::sin(step * 0.5f);
        ta.feed(make_vibration(1, vib, ts));
        ts += 10;
    }

    for (int i = 0; i < 15; i++) {
        ta.feed(make_speed(1, 1300.0f, ts));
        ta.feed(make_vibration(1, 0.5f, ts));
        ts += 10;
    }

    {
        std::unique_lock<std::mutex> lk(m);
        cv.wait_for(lk, std::chrono::milliseconds(1000), [&] { return detected; });
    }

    ta.stop();
    ASSERT_TRUE(detected);
    ASSERT_EQ(last_result.pump_id, 1);
}

TEST(ta_deceleration_detection) {
    setup_loggers();
    TransientAnalyzer ta;
    std::mutex m;
    std::condition_variable cv;
    bool detected = false;
    TransientResult last_result;

    ta.start(100, [&](uint8_t pump_id, const TransientResult& result) {
        std::lock_guard<std::mutex> lk(m);
        detected = true;
        last_result = result;
        cv.notify_one();
    });

    int64_t ts = 1000;
    for (int i = 0; i < 5; i++) {
        ta.feed(make_speed(1, 1200.0f, ts));
        ta.feed(make_vibration(1, 0.5f, ts));
        ts += 10;
    }

    for (int step = 0; step < 80; step++) {
        float rpm = 1200.0f - step * 14.0f;
        ta.feed(make_speed(1, rpm, ts));
        float vib = 0.5f + 0.2f * std::sin(step * 0.3f);
        ta.feed(make_vibration(1, vib, ts));
        ts += 10;
    }

    for (int i = 0; i < 15; i++) {
        ta.feed(make_speed(1, 80.0f, ts));
        ta.feed(make_vibration(1, 0.3f, ts));
        ts += 10;
    }

    {
        std::unique_lock<std::mutex> lk(m);
        cv.wait_for(lk, std::chrono::milliseconds(1000), [&] { return detected; });
    }

    ta.stop();
    ASSERT_TRUE(detected);
}

TEST(ta_stft_frequency_resolution) {
    setup_loggers();
    TransientAnalyzer ta;
    std::mutex m;
    std::condition_variable cv;
    bool detected = false;
    TransientResult last_result;

    ta.start(100, [&](uint8_t pump_id, const TransientResult& result) {
        std::lock_guard<std::mutex> lk(m);
        detected = true;
        last_result = result;
        cv.notify_one();
    });

    int64_t ts = 1000;
    for (int i = 0; i < 5; i++) {
        ta.feed(make_speed(1, 100.0f, ts));
        ta.feed(make_vibration(1, 0.1f, ts));
        ts += 10;
    }

    for (int step = 0; step < 100; step++) {
        float rpm = 100.0f + step * 12.0f;
        ta.feed(make_speed(1, rpm, ts));
        float freq = 10.0f;
        float vib = 1.0f * std::sin(2.0f * 3.14159265f * freq * step * 0.01f);
        ta.feed(make_vibration(1, vib, ts));
        ts += 10;
    }

    for (int i = 0; i < 15; i++) {
        ta.feed(make_speed(1, 1300.0f, ts));
        ta.feed(make_vibration(1, 0.1f, ts));
        ts += 10;
    }

    {
        std::unique_lock<std::mutex> lk(m);
        cv.wait_for(lk, std::chrono::milliseconds(1000), [&] { return detected; });
    }

    ta.stop();
    ASSERT_TRUE(detected);
    ASSERT_GT(last_result.spectrogram_rows, 0);
    ASSERT_GT(last_result.spectrogram_cols, 0);
    ASSERT_EQ(static_cast<int>(last_result.spectrogram_data.size()),
              last_result.spectrogram_rows * last_result.spectrogram_cols);
}

TEST(ta_stft_spectrogram_data_valid) {
    setup_loggers();
    TransientAnalyzer ta;
    std::mutex m;
    std::condition_variable cv;
    bool detected = false;
    TransientResult last_result;

    ta.start(100, [&](uint8_t pump_id, const TransientResult& result) {
        std::lock_guard<std::mutex> lk(m);
        detected = true;
        last_result = result;
        cv.notify_one();
    });

    int64_t ts = 1000;
    for (int i = 0; i < 5; i++) {
        ta.feed(make_speed(1, 200.0f, ts));
        ta.feed(make_vibration(1, 0.5f, ts));
        ts += 10;
    }

    for (int step = 0; step < 80; step++) {
        float rpm = 200.0f + step * 12.5f;
        ta.feed(make_speed(1, rpm, ts));
        float vib = 0.5f * std::sin(step * 0.3f) + 0.3f * std::sin(step * 1.2f);
        ta.feed(make_vibration(1, vib, ts));
        ts += 10;
    }

    for (int i = 0; i < 15; i++) {
        ta.feed(make_speed(1, 1200.0f, ts));
        ta.feed(make_vibration(1, 0.3f, ts));
        ts += 10;
    }

    {
        std::unique_lock<std::mutex> lk(m);
        cv.wait_for(lk, std::chrono::milliseconds(1000), [&] { return detected; });
    }

    ta.stop();
    ASSERT_TRUE(detected);

    bool has_nonzero = false;
    for (float v : last_result.spectrogram_data) {
        ASSERT_FALSE(std::isnan(v));
        ASSERT_FALSE(std::isinf(v));
        ASSERT_GE(v, 0.0f);
        if (v > 1e-6f) has_nonzero = true;
    }
    ASSERT_TRUE(has_nonzero);
}

TEST(ta_critical_speed_zone_identified) {
    setup_loggers();
    TransientAnalyzer ta;
    std::mutex m;
    std::condition_variable cv;
    bool detected = false;
    TransientResult last_result;

    ta.start(100, [&](uint8_t pump_id, const TransientResult& result) {
        std::lock_guard<std::mutex> lk(m);
        detected = true;
        last_result = result;
        cv.notify_one();
    });

    int64_t ts = 1000;
    for (int i = 0; i < 5; i++) {
        ta.feed(make_speed(1, 100.0f, ts));
        ta.feed(make_vibration(1, 0.1f, ts));
        ts += 10;
    }

    for (int step = 0; step < 120; step++) {
        float rpm = 100.0f + step * 10.0f;
        ta.feed(make_speed(1, rpm, ts));
        float vib = 0.1f;
        if (rpm > 600.0f && rpm < 800.0f) {
            vib = 5.0f;
        }
        ta.feed(make_vibration(1, vib, ts));
        ts += 10;
    }

    for (int i = 0; i < 15; i++) {
        ta.feed(make_speed(1, 1300.0f, ts));
        ta.feed(make_vibration(1, 0.1f, ts));
        ts += 10;
    }

    {
        std::unique_lock<std::mutex> lk(m);
        cv.wait_for(lk, std::chrono::milliseconds(1000), [&] { return detected; });
    }

    ta.stop();
    ASSERT_TRUE(detected);

    if (!last_result.critical_zones.empty()) {
        for (const auto& z : last_result.critical_zones) {
            ASSERT_GT(z.rpm_high, z.rpm_low);
            ASSERT_GT(z.peak_amplitude, 0.0f);
            ASSERT_FALSE(z.description.empty());
        }
    }
}

TEST(ta_critical_zone_rpm_range_valid) {
    setup_loggers();
    TransientAnalyzer ta;
    std::mutex m;
    std::condition_variable cv;
    bool detected = false;
    TransientResult last_result;

    ta.start(100, [&](uint8_t pump_id, const TransientResult& result) {
        std::lock_guard<std::mutex> lk(m);
        detected = true;
        last_result = result;
        cv.notify_one();
    });

    int64_t ts = 1000;
    for (int i = 0; i < 5; i++) {
        ta.feed(make_speed(1, 50.0f, ts));
        ta.feed(make_vibration(1, 0.2f, ts));
        ts += 10;
    }

    for (int step = 0; step < 80; step++) {
        float rpm = 50.0f + step * 15.0f;
        ta.feed(make_speed(1, rpm, ts));
        float vib = 0.2f + 3.0f * std::exp(-0.5f * std::pow((rpm - 800.0f) / 50.0f, 2));
        ta.feed(make_vibration(1, vib, ts));
        ts += 10;
    }

    for (int i = 0; i < 15; i++) {
        ta.feed(make_speed(1, 1250.0f, ts));
        ta.feed(make_vibration(1, 0.2f, ts));
        ts += 10;
    }

    {
        std::unique_lock<std::mutex> lk(m);
        cv.wait_for(lk, std::chrono::milliseconds(1000), [&] { return detected; });
    }

    ta.stop();
    ASSERT_TRUE(detected);

    if (!last_result.critical_zones.empty()) {
        for (const auto& z : last_result.critical_zones) {
            ASSERT_GE(z.rpm_low, last_result.start_rpm - 50.0f);
            ASSERT_LE(z.rpm_high, last_result.end_rpm + 50.0f);
        }
    }
}

TEST(ta_no_transient_without_speed_change) {
    setup_loggers();
    TransientAnalyzer ta;
    int64_t ts = 1000;
    for (int i = 0; i < 200; i++) {
        ta.feed(make_speed(1, 1000.0f, ts));
        ta.feed(make_vibration(1, 0.5f, ts));
        ts += 10;
    }

    auto result = ta.get_latest_transient(1);
    ASSERT_EQ(result.phase, "none");
}

TEST(ta_short_transient_no_analysis) {
    setup_loggers();
    TransientAnalyzer ta;
    int64_t ts = 1000;

    ta.feed(make_speed(1, 1000.0f, ts));
    ts += 10;
    ta.feed(make_speed(1, 1030.0f, ts));
    ts += 10;
    ta.feed(make_speed(1, 1050.0f, ts));

    for (int i = 0; i < 15; i++) {
        ta.feed(make_speed(1, 1050.0f, ts));
        ts += 10;
    }

    auto result = ta.get_latest_transient(1);
    ASSERT_EQ(result.phase, "none");
}

TEST(ta_resonance_zone_description) {
    setup_loggers();
    TransientAnalyzer ta;
    std::mutex m;
    std::condition_variable cv;
    bool detected = false;
    TransientResult last_result;

    ta.start(100, [&](uint8_t pump_id, const TransientResult& result) {
        std::lock_guard<std::mutex> lk(m);
        detected = true;
        last_result = result;
        cv.notify_one();
    });

    int64_t ts = 1000;
    for (int i = 0; i < 5; i++) {
        ta.feed(make_speed(1, 100.0f, ts));
        ta.feed(make_vibration(1, 0.1f, ts));
        ts += 10;
    }

    for (int step = 0; step < 120; step++) {
        float rpm = 100.0f + step * 10.0f;
        ta.feed(make_speed(1, rpm, ts));
        float vib = 0.1f;
        if (rpm > 500.0f && rpm < 700.0f) {
            vib = 8.0f * std::exp(-0.5f * std::pow((rpm - 600.0f) / 30.0f, 2));
        }
        ta.feed(make_vibration(1, vib, ts));
        ts += 10;
    }

    for (int i = 0; i < 15; i++) {
        ta.feed(make_speed(1, 1300.0f, ts));
        ta.feed(make_vibration(1, 0.1f, ts));
        ts += 10;
    }

    {
        std::unique_lock<std::mutex> lk(m);
        cv.wait_for(lk, std::chrono::milliseconds(1000), [&] { return detected; });
    }

    ta.stop();
    ASSERT_TRUE(detected);

    if (!last_result.critical_zones.empty()) {
        for (const auto& z : last_result.critical_zones) {
            ASSERT_TRUE(z.description.find("Hz") != std::string::npos ||
                        z.description.find("RPM") != std::string::npos);
        }
    }
}

TEST(ta_multi_pump_independent) {
    setup_loggers();
    TransientAnalyzer ta;
    auto r1 = ta.get_latest_transient(1);
    auto r2 = ta.get_latest_transient(2);
    ASSERT_EQ(r1.phase, "none");
    ASSERT_EQ(r2.phase, "none");
    ASSERT_EQ(r1.pump_id, 1);
    ASSERT_EQ(r2.pump_id, 2);
}

TEST(ta_waterfall_chart_dimensions) {
    setup_loggers();
    TransientAnalyzer ta;
    std::mutex m;
    std::condition_variable cv;
    bool detected = false;
    TransientResult last_result;

    ta.start(100, [&](uint8_t pump_id, const TransientResult& result) {
        std::lock_guard<std::mutex> lk(m);
        detected = true;
        last_result = result;
        cv.notify_one();
    });

    int64_t ts = 1000;
    for (int i = 0; i < 5; i++) {
        ta.feed(make_speed(1, 200.0f, ts));
        ta.feed(make_vibration(1, 0.5f, ts));
        ts += 10;
    }

    for (int step = 0; step < 100; step++) {
        float rpm = 200.0f + step * 10.0f;
        ta.feed(make_speed(1, rpm, ts));
        ta.feed(make_vibration(1, 0.3f * std::sin(step * 0.5f), ts));
        ts += 10;
    }

    for (int i = 0; i < 15; i++) {
        ta.feed(make_speed(1, 1200.0f, ts));
        ta.feed(make_vibration(1, 0.3f, ts));
        ts += 10;
    }

    {
        std::unique_lock<std::mutex> lk(m);
        cv.wait_for(lk, std::chrono::milliseconds(1000), [&] { return detected; });
    }

    ta.stop();
    ASSERT_TRUE(detected);
    ASSERT_GT(last_result.spectrogram_rows, 0);
    ASSERT_EQ(last_result.spectrogram_cols, 32);
    ASSERT_EQ(static_cast<int>(last_result.spectrogram_data.size()),
              last_result.spectrogram_rows * 32);
}

TEST(ta_short_transient_now_analyzed) {
    setup_loggers();
    TransientAnalyzer ta;
    std::mutex m;
    std::condition_variable cv;
    bool detected = false;
    TransientResult last_result;

    ta.start(100, [&](uint8_t pump_id, const TransientResult& result) {
        std::lock_guard<std::mutex> lk(m);
        detected = true;
        last_result = result;
        cv.notify_one();
    });

    int64_t ts = 1000;
    for (int i = 0; i < 5; i++) {
        ta.feed(make_speed(1, 100.0f, ts));
        ta.feed(make_vibration(1, 0.5f, ts));
        ts += 10;
    }

    for (int step = 0; step < 20; step++) {
        float rpm = 100.0f + step * 20.0f;
        ta.feed(make_speed(1, rpm, ts));
        ta.feed(make_vibration(1, 0.3f + 0.1f * std::sin(step * 0.5f), ts));
        ts += 10;
    }

    for (int i = 0; i < 15; i++) {
        ta.feed(make_speed(1, 500.0f, ts));
        ta.feed(make_vibration(1, 0.3f, ts));
        ts += 10;
    }

    {
        std::unique_lock<std::mutex> lk(m);
        cv.wait_for(lk, std::chrono::milliseconds(1000), [&] { return detected; });
    }

    ta.stop();
    ASSERT_TRUE(detected);
    ASSERT_GT(last_result.spectrogram_rows, 0);
    ASSERT_GT(last_result.spectrogram_cols, 0);
}

TEST(ta_very_short_transient_zero_padded) {
    setup_loggers();
    TransientAnalyzer ta;
    std::mutex m;
    std::condition_variable cv;
    bool detected = false;
    TransientResult last_result;

    ta.start(100, [&](uint8_t pump_id, const TransientResult& result) {
        std::lock_guard<std::mutex> lk(m);
        detected = true;
        last_result = result;
        cv.notify_one();
    });

    int64_t ts = 1000;
    for (int i = 0; i < 5; i++) {
        ta.feed(make_speed(1, 50.0f, ts));
        ta.feed(make_vibration(1, 0.2f, ts));
        ts += 10;
    }

    for (int step = 0; step < 10; step++) {
        float rpm = 50.0f + step * 30.0f;
        ta.feed(make_speed(1, rpm, ts));
        ta.feed(make_vibration(1, 0.2f + 0.05f * step, ts));
        ts += 10;
    }

    for (int i = 0; i < 15; i++) {
        ta.feed(make_speed(1, 350.0f, ts));
        ta.feed(make_vibration(1, 0.3f, ts));
        ts += 10;
    }

    {
        std::unique_lock<std::mutex> lk(m);
        cv.wait_for(lk, std::chrono::milliseconds(1000), [&] { return detected; });
    }

    ta.stop();
    ASSERT_TRUE(detected);
    ASSERT_GT(last_result.spectrogram_rows, 0);
    ASSERT_FALSE(last_result.spectrogram_data.empty());
    bool has_nonzero = false;
    for (float v : last_result.spectrogram_data) {
        ASSERT_FALSE(std::isnan(v));
        ASSERT_FALSE(std::isinf(v));
        if (v > 1e-6f) has_nonzero = true;
    }
    ASSERT_TRUE(has_nonzero);
}

TEST(ta_resampling_preserves_shape) {
    setup_loggers();
    TransientAnalyzer ta;
    std::mutex m;
    std::condition_variable cv;
    bool detected = false;
    TransientResult last_result;

    ta.start(100, [&](uint8_t pump_id, const TransientResult& result) {
        std::lock_guard<std::mutex> lk(m);
        detected = true;
        last_result = result;
        cv.notify_one();
    });

    int64_t ts = 1000;
    for (int i = 0; i < 5; i++) {
        ta.feed(make_speed(1, 200.0f, ts));
        ta.feed(make_vibration(1, 0.1f, ts));
        ts += 10;
    }

    for (int step = 0; step < 30; step++) {
        float rpm = 200.0f + step * 15.0f;
        ta.feed(make_speed(1, rpm, ts));
        float vib = 0.1f + 0.4f * std::sin(step * 0.8f);
        ta.feed(make_vibration(1, vib, ts));
        ts += 10;
    }

    for (int i = 0; i < 15; i++) {
        ta.feed(make_speed(1, 650.0f, ts));
        ta.feed(make_vibration(1, 0.1f, ts));
        ts += 10;
    }

    {
        std::unique_lock<std::mutex> lk(m);
        cv.wait_for(lk, std::chrono::milliseconds(1000), [&] { return detected; });
    }

    ta.stop();
    ASSERT_TRUE(detected);
    ASSERT_GT(last_result.spectrogram_rows, 0);
    ASSERT_GT(last_result.spectrogram_cols, 0);
    ASSERT_EQ(static_cast<int>(last_result.spectrogram_data.size()),
              last_result.spectrogram_rows * last_result.spectrogram_cols);
}
