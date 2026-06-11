#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include <deque>
#include <map>
#include <thread>
#include <atomic>
#include <mutex>
#include <functional>
#include <random>

#include "common.h"

class AdaptiveThresholder {
public:
    struct ThresholdUpdate {
        uint8_t pump_id;
        uint8_t sensor_type;
        std::string location;
        float warning_threshold;
        float danger_threshold;
        float anomaly_score;
        float baseline_mean;
        int sample_count;
    };

    using ThresholdCallback = std::function<void(const ThresholdUpdate&)>;

    AdaptiveThresholder();
    ~AdaptiveThresholder();

    AdaptiveThresholder(const AdaptiveThresholder&) = delete;
    AdaptiveThresholder& operator=(const AdaptiveThresholder&) = delete;

    void start(int interval_ms, ThresholdCallback callback);
    void stop();

    void feed(const SensorReading& reading);

    std::vector<AdaptiveThreshold> get_current_thresholds() const;

private:
    struct SensorHistory {
        std::deque<float> values;
        std::deque<int64_t> timestamps;
        float mean = 0.0f;
        float std_dev = 1.0f;
        float warning_threshold = 0.0f;
        float danger_threshold = 0.0f;
        float anomaly_score = 0.0f;
        int sample_count = 0;
        float prev_warning_threshold = 0.0f;
        float prev_danger_threshold = 0.0f;
        bool is_steady_state = false;
        int transient_suppress_count = 0;
        float last_steady_mean = 0.0f;
        float last_steady_std = 1.0f;
        std::map<int64_t, float> cached_thresholds;
        static constexpr size_t MAX_WINDOW = 2000;
        static constexpr float STEADY_STATE_VARIANCE_RATIO = 3.0f;
        static constexpr int STEADY_STATE_MIN_SAMPLES = 50;
        static constexpr int TRANSIENT_SUPPRESS_MAX = 5;
        static constexpr float HYSTERESIS_RATIO = 0.15f;
    };

    struct IsolationTree {
        int split_feature = 0;
        float split_value = 0.0f;
        int left_size = 0;
        int right_size = 0;
        int depth = 0;
        bool is_leaf = false;
    };

    struct ThresholdKey {
        uint8_t pump_id;
        uint8_t sensor_type;
        std::string location;

        bool operator<(const ThresholdKey& o) const {
            if (pump_id != o.pump_id) return pump_id < o.pump_id;
            if (sensor_type != o.sensor_type) return sensor_type < o.sensor_type;
            return location < o.location;
        }
    };

    void threshold_loop();
    void compute_thresholds_for_key(const ThresholdKey& key, SensorHistory& hist);
    bool detect_steady_state(SensorHistory& hist);
    void apply_hysteresis(SensorHistory& hist);
    void cache_threshold(SensorHistory& hist);
    std::vector<float> kde_estimate(const std::vector<float>& sorted_data, const std::vector<float>& eval_points);
    float kde_at_point(float x, const std::vector<float>& sorted_data, float bandwidth);
    float compute_bandwidth_silverman(const std::vector<float>& sorted_data);
    std::vector<IsolationTree> build_isolation_tree(const std::vector<float>& data, int depth, int max_depth);
    float compute_anomaly_score_isolation(const std::vector<IsolationTree>& forest, float value, int sample_size);
    float path_length_single(const std::vector<IsolationTree>& tree, float value, int max_depth);

    std::map<ThresholdKey, SensorHistory> histories_;
    mutable std::mutex data_mutex_;

    ThresholdCallback callback_;
    int interval_ms_ = 30000;
    std::atomic<bool> running_{false};
    std::thread threshold_thread_;

    std::mt19937 rng_{42};

    static constexpr int NUM_ISOLATION_TREES = 100;
    static constexpr int MAX_TREE_DEPTH = 10;
    static constexpr int SUBSAMPLE_SIZE = 256;
    static constexpr float KDE_PERCENTILE_WARNING = 0.95f;
    static constexpr float KDE_PERCENTILE_DANGER = 0.99f;
};
