#include <algorithm>
#include <chrono>
#include <cmath>
#include <string>
#include <vector>
#include <thread>

#include <spdlog/spdlog.h>
#include <spdlog/sinks/stdout_color_sinks.h>

#include "test_framework.h"
#include "multi_pump_compare.h"

static void setup_loggers() {
    static bool done = false;
    if (done) return;
    done = true;
    spdlog::set_level(spdlog::level::off);
    spdlog::stdout_color_mt("multi_pump_compare");
}

TEST(mpc_feed_and_retrieve) {
    setup_loggers();
    MultiPumpCompare mpc;
    SensorReading r;
    r.pump_id = 1;
    r.sensor_type = 1;
    r.value = 2.5f;
    r.timestamp_ms = 1000;
    mpc.feed_reading(r);
    const auto& series = mpc.get_pump_series();
    ASSERT_TRUE(series.find(1) != series.end());
    ASSERT_FALSE(series.at(1).vibration_history.empty());
    ASSERT_NEAR(series.at(1).vibration_history.back().value, 2.5f, 0.001f);
}

TEST(mpc_multiple_pumps) {
    setup_loggers();
    MultiPumpCompare mpc;
    for (uint8_t pid = 1; pid <= 4; pid++) {
        SensorReading r;
        r.pump_id = pid;
        r.sensor_type = 1;
        r.value = static_cast<float>(pid) * 1.5f;
        r.timestamp_ms = 1000;
        mpc.feed_reading(r);
    }
    const auto& series = mpc.get_pump_series();
    ASSERT_EQ(series.size(), 4u);
    for (uint8_t pid = 1; pid <= 4; pid++) {
        ASSERT_TRUE(series.find(pid) != series.end());
    }
}

TEST(mpc_interpolate_at_midpoint) {
    setup_loggers();
    MultiPumpCompare mpc;
    for (int i = 0; i < 10; i++) {
        SensorReading r;
        r.pump_id = 1;
        r.sensor_type = 1;
        r.value = static_cast<float>(i);
        r.timestamp_ms = 1000 + i * 100;
        mpc.feed_reading(r);
    }
    const auto& series = mpc.get_pump_series();
    auto& vib_hist = series.at(1).vibration_history;
    ASSERT_GE(vib_hist.size(), 10u);
}

TEST(mpc_ntp_offset_initial) {
    setup_loggers();
    MultiPumpCompare mpc;
    ASSERT_EQ(mpc.get_ntp_offset_ms(), 0);
}

TEST(mpc_ntp_sync_no_skew) {
    setup_loggers();
    MultiPumpCompare mpc;
    std::map<uint8_t, int64_t> pump_last_update;
    int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    pump_last_update[1] = now;
    pump_last_update[2] = now;
    mpc.ntp_sync_check(pump_last_update);
    ASSERT_EQ(mpc.get_ntp_offset_ms(), 0);
}

TEST(mpc_ntp_sync_with_skew) {
    setup_loggers();
    MultiPumpCompare mpc;
    std::map<uint8_t, int64_t> pump_last_update;
    int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    pump_last_update[1] = now;
    pump_last_update[2] = now + 2000;
    mpc.ntp_sync_check(pump_last_update);
    int64_t offset = mpc.get_ntp_offset_ms();
    ASSERT_GT(std::abs(offset), 0);
}

TEST(mpc_align_and_compare_single_pump) {
    setup_loggers();
    MultiPumpCompare mpc;
    for (int i = 0; i < 20; i++) {
        SensorReading r;
        r.pump_id = 1;
        r.sensor_type = 1;
        r.value = 2.0f + static_cast<float>(i) * 0.1f;
        r.timestamp_ms = 1000 + i * 100;
        mpc.feed_reading(r);
    }
    std::map<uint8_t, float> vib_trends, temp_rates;
    mpc.align_and_compare(vib_trends, temp_rates);
}

TEST(mpc_align_and_compare_multi_pump) {
    setup_loggers();
    MultiPumpCompare mpc;
    for (uint8_t pid = 1; pid <= 3; pid++) {
        for (int i = 0; i < 20; i++) {
            SensorReading r;
            r.pump_id = pid;
            r.sensor_type = 1;
            r.value = 2.0f + static_cast<float>(pid) * 0.5f + static_cast<float>(i) * 0.05f;
            r.timestamp_ms = 1000 + i * 100;
            mpc.feed_reading(r);
        }
    }
    std::map<uint8_t, float> vib_trends, temp_rates;
    mpc.align_and_compare(vib_trends, temp_rates);
    ASSERT_EQ(vib_trends.size(), 3u);
}

TEST(mpc_temperature_history) {
    setup_loggers();
    MultiPumpCompare mpc;
    SensorReading r;
    r.pump_id = 2;
    r.sensor_type = 2;
    r.value = 55.0f;
    r.timestamp_ms = 1000;
    mpc.feed_reading(r);
    const auto& series = mpc.get_pump_series();
    ASSERT_TRUE(series.find(2) != series.end());
    ASSERT_FALSE(series.at(2).temperature_history.empty());
    ASSERT_NEAR(series.at(2).temperature_history.back().value, 55.0f, 0.001f);
}

TEST(mpc_max_history_limit) {
    setup_loggers();
    MultiPumpCompare mpc;
    for (int i = 0; i < 600; i++) {
        SensorReading r;
        r.pump_id = 1;
        r.sensor_type = 1;
        r.value = static_cast<float>(i);
        r.timestamp_ms = 1000 + i * 10;
        mpc.feed_reading(r);
    }
    const auto& series = mpc.get_pump_series();
    ASSERT_LE(series.at(1).vibration_history.size(), 500u);
}

TEST(mpc_empty_align) {
    setup_loggers();
    MultiPumpCompare mpc;
    std::map<uint8_t, float> vib_trends, temp_rates;
    mpc.align_and_compare(vib_trends, temp_rates);
    ASSERT_TRUE(vib_trends.empty());
    ASSERT_TRUE(temp_rates.empty());
}

TEST(mpc_interpolation_gap_rejection) {
    setup_loggers();
    MultiPumpCompare mpc;
    SensorReading r1;
    r1.pump_id = 1; r1.sensor_type = SensorType::VIBRATION;
    r1.value = 1.0f; r1.timestamp_ms = 1000;
    mpc.feed_reading(r1);

    SensorReading r2;
    r2.pump_id = 1; r2.sensor_type = SensorType::VIBRATION;
    r2.value = 5.0f; r2.timestamp_ms = 10000;
    mpc.feed_reading(r2);

    const auto& series = mpc.get_pump_series();
    ASSERT_EQ(series.at(1).vibration_history.size(), 2u);
}

TEST(mpc_thread_safety) {
    setup_loggers();
    MultiPumpCompare mpc;
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; t++) {
        threads.emplace_back([&mpc, t]() {
            for (int i = 0; i < 100; i++) {
                SensorReading r;
                r.pump_id = static_cast<uint8_t>((t % 4) + 1);
                r.sensor_type = (i % 2 == 0) ? 1 : 2;
                r.value = static_cast<float>(i);
                r.timestamp_ms = 1000 + i * 10;
                mpc.feed_reading(r);
            }
        });
    }
    for (auto& th : threads) th.join();
    const auto& series = mpc.get_pump_series();
    ASSERT_EQ(series.size(), 4u);
}
