#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <spdlog/spdlog.h>

#include "transient_analyzer.h"

TransientAnalyzer::TransientAnalyzer() {}

TransientAnalyzer::~TransientAnalyzer() { stop(); }

void TransientAnalyzer::start(int interval_ms, TransientCallback callback) {
    callback_ = std::move(callback);
    interval_ms_ = interval_ms;
    running_.store(true);
    fft_running_.store(true);

    for (int i = 0; i < FFT_POOL_SIZE; i++) {
        fft_workers_.emplace_back(&TransientAnalyzer::fft_worker_loop, this);
    }

    analysis_thread_ = std::thread(&TransientAnalyzer::analysis_loop, this);
    spdlog::get("transient")->info("TransientAnalyzer started, interval={}ms, FFT pool={}", interval_ms_, FFT_POOL_SIZE);
}

void TransientAnalyzer::stop() {
    running_.store(false);
    fft_running_.store(false);
    {
        std::lock_guard<std::mutex> lock(fft_queue_mutex_);
        fft_queue_cv_.notify_all();
    }
    for (auto& w : fft_workers_) {
        if (w.joinable()) w.join();
    }
    fft_workers_.clear();
    if (analysis_thread_.joinable()) analysis_thread_.join();
}

void TransientAnalyzer::feed(const SensorReading& reading) {
    std::lock_guard<std::mutex> lock(data_mutex_);
    auto& state = pump_states_[reading.pump_id];

    if (reading.sensor_type == 4) {
        float rpm = reading.value;
        int64_t ts = reading.timestamp_ms;
        state.speed_history.push_back({rpm, ts});
        while (state.speed_history.size() > PumpTransientState::MAX_SPEED_HISTORY)
            state.speed_history.pop_front();
        detect_phase_change(reading.pump_id, state, rpm, ts);
    }

    if (reading.sensor_type == 1) {
        state.vibration_history.push_back({reading.value, reading.timestamp_ms});
        while (state.vibration_history.size() > PumpTransientState::MAX_VIB_HISTORY)
            state.vibration_history.pop_front();
        if (state.in_transient) {
            state.transient_buffer.push_back({reading.value, reading.timestamp_ms});
            while (state.transient_buffer.size() > PumpTransientState::MAX_TRANSIENT_BUFFER)
                state.transient_buffer.pop_front();
        }
    }
}

TransientResult TransientAnalyzer::get_latest_transient(uint8_t pump_id) const {
    std::lock_guard<std::mutex> lock(data_mutex_);
    auto it = latest_results_.find(pump_id);
    if (it == latest_results_.end()) {
        TransientResult empty;
        empty.pump_id = pump_id;
        empty.phase = "none";
        return empty;
    }
    return it->second;
}

void TransientAnalyzer::detect_phase_change(uint8_t pump_id, PumpTransientState& state,
                                             float current_rpm, int64_t ts) {
    if (state.speed_history.size() < 3) return;

    float prev_rpm = state.speed_history.size() >= 2
        ? state.speed_history[state.speed_history.size() - 2].rpm
        : current_rpm;
    float rpm_change = current_rpm - prev_rpm;

    if (!state.in_transient) {
        if (std::abs(rpm_change) > RPM_CHANGE_THRESHOLD) {
            state.in_transient = true;
            state.phase = rpm_change > 0 ? "acceleration" : "deceleration";
            state.phase_start_rpm = prev_rpm;
            state.phase_start_ts = ts;
            state.transient_buffer.clear();
            spdlog::get("transient")->info(
                "Pump {} transient detected: {} from {:.0f} RPM",
                pump_id, state.phase, prev_rpm);
        }
    } else {
        int stable_count = 0;
        size_t start_idx = state.speed_history.size() >= STABLE_COUNT_NEEDED
            ? state.speed_history.size() - STABLE_COUNT_NEEDED : 0;
        for (size_t i = start_idx; i < state.speed_history.size(); i++) {
            if (std::abs(state.speed_history[i].rpm - current_rpm) < STABLE_RPM_TOLERANCE)
                stable_count++;
        }

        bool direction_reversed = (state.phase == "acceleration" && rpm_change < -RPM_CHANGE_THRESHOLD)
                               || (state.phase == "deceleration" && rpm_change > RPM_CHANGE_THRESHOLD);

        if ((stable_count >= STABLE_COUNT_NEEDED) || direction_reversed) {
            state.phase_end_rpm = current_rpm;
            state.phase_end_ts = ts;
            state.in_transient = false;

            if (!state.transient_buffer.empty()) {
                auto result = analyze_transient(pump_id, state);
                latest_results_[pump_id] = result;
                if (callback_) callback_(pump_id, result);
            }

            spdlog::get("transient")->info(
                "Pump {} transient ended: {:.0f}->{:.0f} RPM, {} samples",
                pump_id, state.phase_start_rpm, current_rpm, state.transient_buffer.size());

            state.last_stable_rpm = current_rpm;
            state.transient_buffer.clear();
            state.current_phase = "stable";
        }
    }
}

TransientResult TransientAnalyzer::analyze_transient(uint8_t pump_id, PumpTransientState& state) {
    TransientResult result;
    result.pump_id = pump_id;
    result.phase = state.phase;
    result.start_rpm = state.phase_start_rpm;
    result.end_rpm = state.phase_end_rpm;
    result.duration_ms = static_cast<float>(state.phase_end_ts - state.phase_start_ts);
    result.timestamp_ms = state.phase_end_ts;

    std::vector<float> signal;
    signal.reserve(state.transient_buffer.size());
    for (const auto& v : state.transient_buffer) {
        signal.push_back(v.value);
    }

    if (signal.empty()) {
        result.spectrogram_rows = 0;
        result.spectrogram_cols = 0;
        return result;
    }

    signal = zero_pad_signal(signal, MIN_TRANSIENT_SAMPLES);

    if (signal.size() < static_cast<size_t>(STFT_WINDOW_SIZE * 2)) {
        signal = resample_signal(signal, STFT_WINDOW_SIZE * 4);
    }

    auto spectrogram = compute_stft(signal, STFT_WINDOW_SIZE, STFT_HOP_SIZE, STFT_FFT_SIZE);

    int n_frames = (static_cast<int>(signal.size()) - STFT_WINDOW_SIZE) / STFT_HOP_SIZE + 1;
    if (n_frames < 1) n_frames = 1;
    int n_freq = STFT_FFT_SIZE / 2;

    result.spectrogram_rows = n_frames;
    result.spectrogram_cols = n_freq;
    result.spectrogram_data = spectrogram;

    float sample_rate = 1000.0f;
    if (state.transient_buffer.size() >= 2) {
        float dt = static_cast<float>(state.transient_buffer.back().timestamp_ms
                 - state.transient_buffer.front().timestamp_ms);
        if (dt > 0.0f) {
            sample_rate = (state.transient_buffer.size() - 1) * 1000.0f / dt;
        }
    }

    result.critical_zones = identify_critical_zones(
        spectrogram, n_frames, n_freq,
        state.phase_start_rpm, state.phase_end_rpm, sample_rate);

    spdlog::get("transient")->info(
        "Pump {} analysis: {} phase, {:.0f}->{:.0f} RPM, {}ms, {}x{} spectrogram, {} critical zones",
        pump_id, result.phase, result.start_rpm, result.end_rpm, result.duration_ms,
        result.spectrogram_rows, result.spectrogram_cols, result.critical_zones.size());

    return result;
}

std::vector<float> TransientAnalyzer::zero_pad_signal(const std::vector<float>& signal, int min_size) const {
    if (static_cast<int>(signal.size()) >= min_size) return signal;

    int pad_total = min_size - static_cast<int>(signal.size());
    int pad_before = pad_total / 2;
    int pad_after = pad_total - pad_before;

    std::vector<float> padded;
    padded.reserve(min_size);
    padded.insert(padded.end(), pad_before, 0.0f);
    padded.insert(padded.end(), signal.begin(), signal.end());
    padded.insert(padded.end(), pad_after, 0.0f);

    return padded;
}

std::vector<float> TransientAnalyzer::resample_signal(const std::vector<float>& signal, int target_size) const {
    if (signal.empty() || target_size <= 0) return signal;
    if (static_cast<int>(signal.size()) == target_size) return signal;

    std::vector<float> resampled(target_size);
    float ratio = static_cast<float>(signal.size() - 1) / static_cast<float>(target_size - 1);

    for (int i = 0; i < target_size; i++) {
        float src_pos = i * ratio;
        int lo = static_cast<int>(src_pos);
        int hi = lo + 1;
        if (hi >= static_cast<int>(signal.size())) hi = static_cast<int>(signal.size()) - 1;
        if (lo < 0) lo = 0;

        float alpha = src_pos - lo;
        alpha = std::max(0.0f, std::min(1.0f, alpha));
        resampled[i] = signal[lo] * (1.0f - alpha) + signal[hi] * alpha;
    }

    return resampled;
}

std::vector<float> TransientAnalyzer::compute_stft(
    const std::vector<float>& signal, int window_size, int hop_size, int fft_size) {
    std::vector<float> spectrogram;
    int n_frames = (static_cast<int>(signal.size()) - window_size) / hop_size + 1;
    if (n_frames < 1) return spectrogram;

    spectrogram.reserve(n_frames * (fft_size / 2));

    for (int frame = 0; frame < n_frames; frame++) {
        int offset = frame * hop_size;
        std::vector<float> windowed(fft_size, 0.0f);
        for (int i = 0; i < window_size && offset + i < static_cast<int>(signal.size()); i++) {
            float w = 0.5f * (1.0f - std::cos(2.0f * 3.14159265f * i / (window_size - 1)));
            windowed[i] = signal[offset + i] * w;
        }

        int n = fft_size;
        for (int i = 1, j = 0; i < n; i++) {
            int bit = n >> 1;
            while (j & bit) { j ^= bit; bit >>= 1; }
            j ^= bit;
            if (i < j) std::swap(windowed[i], windowed[j]);
        }

        for (int len = 2; len <= n; len <<= 1) {
            float ang = -2.0f * 3.14159265f / len;
            for (int i = 0; i < n; i += len) {
                for (int j = 0; j < len / 2; j++) {
                    float cs = std::cos(ang * j), sn = std::sin(ang * j);
                    float u = windowed[i + j], v = windowed[i + j + len / 2] * cs - 0 * sn;
                    windowed[i + j + len / 2] = u - (windowed[i + j + len / 2] * sn + 0 * cs);
                    windowed[i + j] = u + (windowed[i + j + len / 2] + v - u);
                }
            }
        }

        for (int k = 0; k < fft_size / 2; k++) {
            float re = windowed[k];
            float im = (k == 0 || k == fft_size / 2) ? 0.0f : windowed[fft_size - k];
            float mag = std::sqrt(re * re + im * im) / fft_size;
            spectrogram.push_back(mag);
        }
    }

    return spectrogram;
}

std::vector<CriticalSpeedZone> TransientAnalyzer::identify_critical_zones(
    const std::vector<float>& spectrogram, int rows, int cols,
    float rpm_start, float rpm_end, float sample_rate) {
    std::vector<CriticalSpeedZone> zones;

    if (rows < 2 || cols < 2 || spectrogram.empty()) return zones;

    std::vector<float> col_max(cols, 0.0f);
    std::vector<float> col_mean(cols, 0.0f);

    for (int r = 0; r < rows; r++) {
        for (int c = 0; c < cols; c++) {
            float val = spectrogram[r * cols + c];
            col_max[c] = std::max(col_max[c], val);
            col_mean[c] += val;
        }
    }

    for (int c = 0; c < cols; c++) {
        col_mean[c] /= rows;
    }

    float global_max = *std::max_element(col_max.begin(), col_max.end());
    if (global_max < 1e-8f) return zones;

    float threshold = global_max * 0.5f;

    bool in_zone = false;
    int zone_start = 0;

    for (int c = 0; c < cols; c++) {
        if (col_max[c] > threshold && !in_zone) {
            in_zone = true;
            zone_start = c;
        } else if ((col_max[c] <= threshold || c == cols - 1) && in_zone) {
            in_zone = false;
            int zone_end = c;

            float peak_amp = 0.0f;
            int peak_col = zone_start;
            for (int cc = zone_start; cc <= zone_end && cc < cols; cc++) {
                if (col_max[cc] > peak_amp) {
                    peak_amp = col_max[cc];
                    peak_col = cc;
                }
            }

            float freq_resolution = sample_rate / (2.0f * cols);
            float peak_freq = peak_col * freq_resolution;

            float rpm_per_frame = (rpm_end - rpm_start) / rows;
            float rpm_at_peak = rpm_start + peak_col * rpm_per_frame;

            float zone_freq_low = zone_start * freq_resolution;
            float zone_freq_high = zone_end * freq_resolution;

            float rpm_low = rpm_start + zone_start * rpm_per_frame;
            float rpm_high = rpm_start + zone_end * rpm_per_frame;

            bool is_resonance = (peak_amp > global_max * CRITICAL_AMPLITUDE_FACTOR * 0.5f) ||
                               (peak_amp > col_mean[peak_col] * CRITICAL_AMPLITUDE_FACTOR);

            if (is_resonance && peak_amp > global_max * 0.3f) {
                CriticalSpeedZone zone;
                zone.rpm_low = std::min(rpm_low, rpm_high);
                zone.rpm_high = std::max(rpm_low, rpm_high);
                zone.peak_amplitude = peak_amp;
                zone.description = "Resonance zone at " + std::to_string(static_cast<int>(peak_freq)) +
                                   "Hz (peak at " + std::to_string(static_cast<int>(rpm_at_peak)) + " RPM)";
                zones.push_back(zone);
            }
        }
    }

    if (zones.empty() && global_max > 0.01f) {
        int peak_col = std::max_element(col_max.begin(), col_max.end()) - col_max.begin();
        float peak_freq = peak_col * (sample_rate / (2.0f * cols));
        float rpm_at_peak = rpm_start + (rpm_end - rpm_start) * peak_col / cols;
        CriticalSpeedZone zone;
        zone.rpm_low = rpm_at_peak - 20;
        zone.rpm_high = rpm_at_peak + 20;
        zone.peak_amplitude = global_max;
        zone.description = "Peak amplitude at " + std::to_string(static_cast<int>(peak_freq)) +
                           "Hz near " + std::to_string(static_cast<int>(rpm_at_peak)) + " RPM";
        zones.push_back(zone);
    }

    return zones;
}

float TransientAnalyzer::compute_rms(const std::vector<float>& signal) {
    if (signal.empty()) return 0.0f;
    float sum = 0.0f;
    for (float v : signal) sum += v * v;
    return std::sqrt(sum / signal.size());
}

void TransientAnalyzer::analysis_loop() {
    while (running_.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(interval_ms_));
        if (!running_.load()) break;
    }
}

std::future<std::vector<float>> TransientAnalyzer::submit_fft_task(
    std::vector<float> signal, int window_size, int hop_size, int fft_size) {
    auto promise = std::promise<std::vector<float>>();
    auto future = promise.get_future();

    {
        std::lock_guard<std::mutex> lock(fft_queue_mutex_);
        fft_task_queue_.push([this, s = std::move(signal), window_size, hop_size, fft_size, p = std::move(promise)]() mutable {
            auto result = compute_stft(s, window_size, hop_size, fft_size);
            p.set_value(std::move(result));
        });
    }
    fft_queue_cv_.notify_one();

    return future;
}

void TransientAnalyzer::fft_worker_loop() {
    while (fft_running_.load()) {
        std::function<void()> task;
        {
            std::unique_lock<std::mutex> lock(fft_queue_mutex_);
            fft_queue_cv_.wait_for(lock, std::chrono::milliseconds(100), [this] {
                return !fft_task_queue_.empty() || !fft_running_.load();
            });
            if (!fft_running_.load() && fft_task_queue_.empty()) return;
            if (fft_task_queue_.empty()) continue;
            task = std::move(fft_task_queue_.front());
            fft_task_queue_.pop();
        }
        task();
    }
}
