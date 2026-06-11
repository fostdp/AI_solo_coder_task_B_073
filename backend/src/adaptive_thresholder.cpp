#include <algorithm>
#include <chrono>
#include <cmath>
#include <numeric>
#include <spdlog/spdlog.h>

#include "adaptive_thresholder.h"

AdaptiveThresholder::AdaptiveThresholder() {}

AdaptiveThresholder::~AdaptiveThresholder() { stop(); }

void AdaptiveThresholder::start(int interval_ms, ThresholdCallback callback) {
    callback_ = std::move(callback);
    interval_ms_ = interval_ms;
    running_.store(true);
    threshold_thread_ = std::thread(&AdaptiveThresholder::threshold_loop, this);
    spdlog::get("adaptive_thresholder")->info("AdaptiveThresholder started, interval={}ms", interval_ms_);
}

void AdaptiveThresholder::stop() {
    running_.store(false);
    if (threshold_thread_.joinable()) threshold_thread_.join();
}

void AdaptiveThresholder::feed(const SensorReading& reading) {
    std::lock_guard<std::mutex> lock(data_mutex_);
    ThresholdKey key{reading.pump_id, reading.sensor_type, reading.location};
    auto& hist = histories_[key];
    hist.values.push_back(reading.value);
    hist.timestamps.push_back(reading.timestamp_ms);
    hist.sample_count++;
    while (hist.values.size() > SensorHistory::MAX_WINDOW) {
        hist.values.pop_front();
        hist.timestamps.pop_front();
    }
}

std::vector<AdaptiveThreshold> AdaptiveThresholder::get_current_thresholds() const {
    std::vector<AdaptiveThreshold> result;
    std::lock_guard<std::mutex> lock(data_mutex_);
    for (const auto& [key, hist] : histories_) {
        AdaptiveThreshold at;
        at.pump_id = key.pump_id;
        at.sensor_type = key.sensor_type;
        at.location = key.location;
        at.warning_threshold = hist.warning_threshold;
        at.danger_threshold = hist.danger_threshold;
        at.baseline_mean = hist.mean;
        at.baseline_std = hist.std_dev;
        at.confidence = hist.sample_count >= 100 ? 0.9f : hist.sample_count / 100.0f;
        at.sample_count = hist.sample_count;
        at.computed_at_ms = hist.timestamps.empty() ? 0 : hist.timestamps.back();
        result.push_back(at);
    }
    return result;
}

void AdaptiveThresholder::threshold_loop() {
    while (running_.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(interval_ms_));
        if (!running_.load()) break;
        try {
            std::lock_guard<std::mutex> lock(data_mutex_);
            for (auto& [key, hist] : histories_) {
                if (hist.values.size() < 100) continue;
                compute_thresholds_for_key(key, hist);
                if (callback_) {
                    ThresholdUpdate upd;
                    upd.pump_id = key.pump_id;
                    upd.sensor_type = key.sensor_type;
                    upd.location = key.location;
                    upd.warning_threshold = hist.warning_threshold;
                    upd.danger_threshold = hist.danger_threshold;
                    upd.anomaly_score = hist.anomaly_score;
                    upd.baseline_mean = hist.mean;
                    upd.sample_count = hist.sample_count;
                    callback_(upd);
                }
            }
        } catch (const std::exception& e) {
            spdlog::get("adaptive_thresholder")->error("Threshold computation error: {}", e.what());
        }
    }
}

void AdaptiveThresholder::compute_thresholds_for_key(const ThresholdKey& key, SensorHistory& hist) {
    std::vector<float> sorted_vals(hist.values.begin(), hist.values.end());
    std::sort(sorted_vals.begin(), sorted_vals.end());

    float sum = std::accumulate(sorted_vals.begin(), sorted_vals.end(), 0.0f);
    hist.mean = sum / sorted_vals.size();

    float sq_sum = 0.0f;
    for (float v : sorted_vals) {
        float diff = v - hist.mean;
        sq_sum += diff * diff;
    }
    hist.std_dev = std::sqrt(sq_sum / sorted_vals.size());
    if (hist.std_dev < 1e-6f) hist.std_dev = 1e-6f;

    if (!detect_steady_state(hist)) {
        hist.transient_suppress_count++;
        if (hist.transient_suppress_count <= SensorHistory::TRANSIENT_SUPPRESS_MAX
            && hist.prev_warning_threshold > 0.0f) {
            spdlog::get("adaptive_thresholder")->debug(
                "Pump {} {} {}: transient detected (suppress {}/{}), holding previous thresholds",
                key.pump_id, sensor_type_name(key.sensor_type), key.location,
                hist.transient_suppress_count, SensorHistory::TRANSIENT_SUPPRESS_MAX);
            return;
        }
        spdlog::get("adaptive_thresholder")->warn(
            "Pump {} {} {}: prolonged transient ({} cycles), recomputing thresholds",
            key.pump_id, sensor_type_name(key.sensor_type), key.location,
            hist.transient_suppress_count);
    } else {
        hist.transient_suppress_count = 0;
        hist.last_steady_mean = hist.mean;
        hist.last_steady_std = hist.std_dev;
    }

    hist.prev_warning_threshold = hist.warning_threshold;
    hist.prev_danger_threshold = hist.danger_threshold;

    std::vector<float> eval_points;
    int n_eval = 200;
    float vmin = sorted_vals.front();
    float vmax = sorted_vals.back();
    float vrange = vmax - vmin;
    if (vrange < 1e-6f) vrange = 1.0f;
    for (int i = 0; i < n_eval; i++) {
        eval_points.push_back(vmin - vrange * 0.05f + (vrange * 1.1f) * i / (n_eval - 1));
    }

    auto kde_vals = kde_estimate(sorted_vals, eval_points);
    if (kde_vals.empty()) return;

    float kde_max = *std::max_element(kde_vals.begin(), kde_vals.end());
    if (kde_max < 1e-10f) kde_max = 1e-10f;

    float cdf = 0.0f;
    float total_density = 0.0f;
    for (float kv : kde_vals) total_density += kv;

    float warning_cdf_target = KDE_PERCENTILE_WARNING * total_density;
    float danger_cdf_target = KDE_PERCENTILE_DANGER * total_density;

    float new_warning = vmax;
    float new_danger = vmax;

    cdf = 0.0f;
    for (size_t i = 0; i < kde_vals.size(); i++) {
        cdf += kde_vals[i];
        if (cdf >= warning_cdf_target && new_warning == vmax) {
            new_warning = eval_points[i];
        }
        if (cdf >= danger_cdf_target && new_danger == vmax) {
            new_danger = eval_points[i];
            break;
        }
    }

    hist.warning_threshold = new_warning;
    hist.danger_threshold = new_danger;

    apply_hysteresis(hist);

    float latest_val = hist.values.back();
    std::vector<std::vector<IsolationTree>> forest;
    std::uniform_int_distribution<int> idx_dist(0, static_cast<int>(sorted_vals.size()) - 1);

    for (int t = 0; t < NUM_ISOLATION_TREES; t++) {
        std::vector<float> subsample;
        int subsize = std::min(SUBSAMPLE_SIZE, static_cast<int>(sorted_vals.size()));
        for (int s = 0; s < subsize; s++) {
            subsample.push_back(sorted_vals[idx_dist(rng_)]);
        }
        auto tree = build_isolation_tree(subsample, 0, MAX_TREE_DEPTH);
        forest.push_back(tree);
    }

    float avg_path = 0.0f;
    for (const auto& tree : forest) {
        avg_path += path_length_single(tree, latest_val, MAX_TREE_DEPTH);
    }
    avg_path /= NUM_ISOLATION_TREES;

    float c_n = 2.0f * (std::log(static_cast<float>(sorted_vals.size()) - 1.0f) + 0.5772f)
                - 2.0f * (sorted_vals.size() - 1.0f) / sorted_vals.size();
    float anomaly = std::pow(2.0f, -avg_path / c_n);
    hist.anomaly_score = std::max(0.0f, std::min(1.0f, anomaly));

    cache_threshold(hist);

    spdlog::get("adaptive_thresholder")->debug(
        "Pump {} {} {}: warn={:.2f} danger={:.2f} anomaly={:.3f} n={} steady={}",
        key.pump_id, sensor_type_name(key.sensor_type), key.location,
        hist.warning_threshold, hist.danger_threshold, hist.anomaly_score, hist.sample_count,
        hist.is_steady_state);
}

bool AdaptiveThresholder::detect_steady_state(SensorHistory& hist) {
    if (hist.values.size() < static_cast<size_t>(SensorHistory::STEADY_STATE_MIN_SAMPLES)) {
        hist.is_steady_state = false;
        return false;
    }

    size_t n = hist.values.size();
    size_t half = n / 2;
    float recent_mean = 0.0f;
    float recent_var = 0.0f;
    float older_mean = 0.0f;
    float older_var = 0.0f;

    for (size_t i = half; i < n; i++) {
        recent_mean += hist.values[i];
    }
    recent_mean /= (n - half);
    for (size_t i = half; i < n; i++) {
        float d = hist.values[i] - recent_mean;
        recent_var += d * d;
    }
    recent_var /= (n - half);

    for (size_t i = 0; i < half; i++) {
        older_mean += hist.values[i];
    }
    older_mean /= half;
    for (size_t i = 0; i < half; i++) {
        float d = hist.values[i] - older_mean;
        older_var += d * d;
    }
    older_var /= half;

    float mean_shift = std::abs(recent_mean - older_mean);
    float baseline_std = std::sqrt(older_var);
    if (baseline_std < 1e-6f) baseline_std = 1e-6f;

    float shift_ratio = mean_shift / baseline_std;

    float variance_ratio = recent_var / (older_var > 1e-6f ? older_var : 1e-6f);

    bool steady = shift_ratio < SensorHistory::STEADY_STATE_VARIANCE_RATIO
               && variance_ratio < SensorHistory::STEADY_STATE_VARIANCE_RATIO;

    if (hist.is_steady_state && !steady) {
        hist.is_steady_state = false;
        spdlog::get("adaptive_thresholder")->info(
            "Operating condition change detected: shift_ratio={:.2f}, var_ratio={:.2f}",
            shift_ratio, variance_ratio);
    } else if (!hist.is_steady_state && steady) {
        hist.is_steady_state = true;
    }

    return hist.is_steady_state;
}

void AdaptiveThresholder::apply_hysteresis(SensorHistory& hist) {
    if (hist.prev_warning_threshold <= 0.0f) return;

    float hysteresis_w = hist.prev_warning_threshold * SensorHistory::HYSTERESIS_RATIO;
    float hysteresis_d = hist.prev_danger_threshold * SensorHistory::HYSTERESIS_RATIO;

    float delta_w = hist.warning_threshold - hist.prev_warning_threshold;
    if (std::abs(delta_w) < hysteresis_w) {
        hist.warning_threshold = hist.prev_warning_threshold;
    }

    float delta_d = hist.danger_threshold - hist.prev_danger_threshold;
    if (std::abs(delta_d) < hysteresis_d) {
        hist.danger_threshold = hist.prev_danger_threshold;
    }
}

void AdaptiveThresholder::cache_threshold(SensorHistory& hist) {
    if (hist.timestamps.empty()) return;
    int64_t ts = hist.timestamps.back();
    hist.cached_thresholds[ts] = hist.warning_threshold;
    while (hist.cached_thresholds.size() > 100) {
        hist.cached_thresholds.erase(hist.cached_thresholds.begin());
    }
}

std::vector<float> AdaptiveThresholder::kde_estimate(
    const std::vector<float>& sorted_data, const std::vector<float>& eval_points) {
    float h = compute_bandwidth_silverman(sorted_data);
    std::vector<float> result(eval_points.size(), 0.0f);
    float n = static_cast<float>(sorted_data.size());
    for (size_t i = 0; i < eval_points.size(); i++) {
        result[i] = kde_at_point(eval_points[i], sorted_data, h) / n;
    }
    return result;
}

float AdaptiveThresholder::kde_at_point(float x, const std::vector<float>& sorted_data, float bandwidth) {
    float density = 0.0f;
    float inv_h = 1.0f / bandwidth;
    for (float xi : sorted_data) {
        float u = (x - xi) * inv_h;
        density += std::exp(-0.5f * u * u) * 0.3989422804f * inv_h;
    }
    return density;
}

float AdaptiveThresholder::compute_bandwidth_silverman(const std::vector<float>& sorted_data) {
    float n = static_cast<float>(sorted_data.size());
    float iqr = sorted_data[static_cast<size_t>(n * 0.75)] - sorted_data[static_cast<size_t>(n * 0.25)];
    float sum = 0.0f;
    float mean = std::accumulate(sorted_data.begin(), sorted_data.end(), 0.0f) / n;
    for (float v : sorted_data) { float d = v - mean; sum += d * d; }
    float sd = std::sqrt(sum / n);
    float s = std::min(sd, iqr / 1.34f);
    if (s < 1e-6f) s = 1e-6f;
    return 0.9f * s * std::pow(n, -0.2f);
}

std::vector<AdaptiveThresholder::IsolationTree> AdaptiveThresholder::build_isolation_tree(
    const std::vector<float>& data, int depth, int max_depth) {
    std::vector<IsolationTree> nodes;
    if (data.size() <= 1 || depth >= max_depth) {
        IsolationTree leaf;
        leaf.is_leaf = true;
        leaf.depth = depth;
        leaf.left_size = 0;
        leaf.right_size = 0;
        nodes.push_back(leaf);
        return nodes;
    }

    float vmin = *std::min_element(data.begin(), data.end());
    float vmax = *std::max_element(data.begin(), data.end());
    if (vmax - vmin < 1e-8f) {
        IsolationTree leaf;
        leaf.is_leaf = true;
        leaf.depth = depth;
        nodes.push_back(leaf);
        return nodes;
    }

    std::uniform_real_distribution<float> dist(vmin, vmax);
    float split_val = dist(rng_);

    std::vector<float> left_data, right_data;
    for (float v : data) {
        if (v < split_val) left_data.push_back(v);
        else right_data.push_back(v);
    }

    if (left_data.empty() || right_data.empty()) {
        IsolationTree leaf;
        leaf.is_leaf = true;
        leaf.depth = depth;
        nodes.push_back(leaf);
        return nodes;
    }

    IsolationTree node;
    node.is_leaf = false;
    node.split_value = split_val;
    node.depth = depth;
    node.split_feature = 0;

    auto left_nodes = build_isolation_tree(left_data, depth + 1, max_depth);
    auto right_nodes = build_isolation_tree(right_data, depth + 1, max_depth);

    node.left_size = static_cast<int>(left_nodes.size());
    node.right_size = static_cast<int>(right_nodes.size());
    nodes.push_back(node);

    nodes.insert(nodes.end(), left_nodes.begin(), left_nodes.end());
    nodes.insert(nodes.end(), right_nodes.begin(), right_nodes.end());

    return nodes;
}

float AdaptiveThresholder::path_length_single(
    const std::vector<IsolationTree>& tree, float value, int max_depth) {
    int idx = 0;
    int depth = 0;
    while (idx < static_cast<int>(tree.size())) {
        const auto& node = tree[idx];
        if (node.is_leaf) {
            return static_cast<float>(depth);
        }
        if (value < node.split_value) {
            idx = idx + 1;
        } else {
            idx = idx + 1 + node.left_size;
        }
        depth++;
        if (depth >= max_depth) return static_cast<float>(max_depth);
    }
    return static_cast<float>(depth);
}

float AdaptiveThresholder::compute_anomaly_score_isolation(
    const std::vector<IsolationTree>& forest, float value, int sample_size) {
    float avg_path = 0.0f;
    for (const auto& tree : forest) {
        avg_path += path_length_single(tree, value, MAX_TREE_DEPTH);
    }
    avg_path /= forest.size();

    float c_n = 2.0f * (std::log(static_cast<float>(sample_size - 1)) + 0.5772f)
                - 2.0f * (sample_size - 1) / static_cast<float>(sample_size);
    return std::pow(2.0f, -avg_path / c_n);
}
