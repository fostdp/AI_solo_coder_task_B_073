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
#include <condition_variable>
#include <queue>
#include <future>

#include "common.h"

using TransientCallback = std::function<void(uint8_t pump_id, const TransientResult&)>;

class TransientAnalyzer {
public:
    TransientAnalyzer();
    ~TransientAnalyzer();

    TransientAnalyzer(const TransientAnalyzer&) = delete;
    TransientAnalyzer& operator=(const TransientAnalyzer&) = delete;

    void start(int interval_ms, TransientCallback callback);
    void stop();

    void feed(const SensorReading& reading);

    TransientResult get_latest_transient(uint8_t pump_id) const;

private:
    struct SpeedRecord {
        float rpm;
        int64_t timestamp_ms;
    };

    struct VibrationRecord {
        float value;
        int64_t timestamp_ms;
    };

    struct PumpTransientState {
        std::deque<SpeedRecord> speed_history;
        std::deque<VibrationRecord> vibration_history;
        std::string current_phase;
        float phase_start_rpm = 0.0f;
        float phase_end_rpm = 0.0f;
        int64_t phase_start_ts = 0;
        int64_t phase_end_ts = 0;
        bool in_transient = false;
        std::deque<VibrationRecord> transient_buffer;
        float last_stable_rpm = 0.0f;
        static constexpr size_t MAX_SPEED_HISTORY = 5000;
        static constexpr size_t MAX_VIB_HISTORY = 10000;
        static constexpr size_t MAX_TRANSIENT_BUFFER = 20000;
    };

    struct FFTTask {
        std::vector<float> signal;
        int window_size;
        int hop_size;
        int fft_size;
        std::promise<std::vector<float>> promise;
    };

    void analysis_loop();
    void detect_phase_change(uint8_t pump_id, PumpTransientState& state, float current_rpm, int64_t ts);
    TransientResult analyze_transient(uint8_t pump_id, PumpTransientState& state);
    std::vector<float> resample_signal(const std::vector<float>& signal, int target_size) const;
    std::vector<float> zero_pad_signal(const std::vector<float>& signal, int min_size) const;
    std::vector<float> compute_stft(const std::vector<float>& signal, int window_size, int hop_size, int fft_size);
    std::future<std::vector<float>> submit_fft_task(std::vector<float> signal, int window_size, int hop_size, int fft_size);
    void fft_worker_loop();
    std::vector<CriticalSpeedZone> identify_critical_zones(const std::vector<float>& spectrogram,
                                                            int rows, int cols,
                                                            float rpm_start, float rpm_end,
                                                            float sample_rate);
    float compute_rms(const std::vector<float>& signal);

    std::map<uint8_t, PumpTransientState> pump_states_;
    std::map<uint8_t, TransientResult> latest_results_;
    mutable std::mutex data_mutex_;

    TransientCallback callback_;
    int interval_ms_ = 2000;
    std::atomic<bool> running_{false};
    std::thread analysis_thread_;

    std::vector<std::thread> fft_workers_;
    std::queue<std::function<void()>> fft_task_queue_;
    std::mutex fft_queue_mutex_;
    std::condition_variable fft_queue_cv_;
    std::atomic<bool> fft_running_{false};
    static constexpr int FFT_POOL_SIZE = 2;

    static constexpr float RPM_CHANGE_THRESHOLD = 30.0f;
    static constexpr float STABLE_RPM_TOLERANCE = 5.0f;
    static constexpr int STABLE_COUNT_NEEDED = 10;
    static constexpr int MIN_TRANSIENT_SAMPLES = 64;
    static constexpr int STFT_WINDOW_SIZE = 64;
    static constexpr int STFT_HOP_SIZE = 16;
    static constexpr int STFT_FFT_SIZE = 64;
    static constexpr float CRITICAL_AMPLITUDE_FACTOR = 2.0f;
};
