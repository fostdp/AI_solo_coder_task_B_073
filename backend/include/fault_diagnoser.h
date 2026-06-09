#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include <map>
#include <thread>
#include <atomic>
#include <mutex>
#include <condition_variable>
#include <functional>
#include <queue>

#include "common.h"

struct CNNConfig {
    int input_size = 64;
    std::vector<float> conv1_weights;
    int conv1_kernel_size = 7;
    float conv1_bias = 0.0f;
    std::vector<float> conv2_weights;
    int conv2_kernel_size = 5;
    float conv2_bias = 0.0f;
    int fc1_size = 32;
    int fc2_size = 5;
    float weight_scale = 0.05f;
    float weight_freq = 0.1f;
    int n_rollers = 9;
    double d_roller = 0.0127;
    double d_pitch = 0.0765;
    double contact_angle_deg = 15.9;
    float sampling_rate = 1000.0f;
    float envelope_alpha = 0.05f;
    int samples_per_rev = 64;
    int min_samples = 256;
    int max_buffer = 1024;
    float fault_freq_tolerance = 5.0f;
    int max_harmonic = 5;
    float cnn_weight = 0.6f;
    float feature_weight = 0.4f;
    float low_confidence_threshold = 0.35f;
    float base_rpm = 1490.0f;
    std::vector<float> severity_rms_thresholds = {2.0f, 4.0f, 6.0f};
    std::vector<float> severity_conf_thresholds = {0.5f, 0.7f, 0.8f};
    float seal_temp_threshold = 55.0f;
    float seal_temp_range = 20.0f;
    float seal_kurtosis_threshold = 4.0f;
    float seal_kurtosis_range = 6.0f;
};

using DiagnosisCallback = std::function<void(uint8_t pump_id, const DiagnosisResult&)>;

class FaultDiagnoser {
public:
    explicit FaultDiagnoser(const std::string& config_path = "");
    ~FaultDiagnoser();

    FaultDiagnoser(const FaultDiagnoser&) = delete;
    FaultDiagnoser& operator=(const FaultDiagnoser&) = delete;

    void start(int interval_ms, DiagnosisCallback callback);
    void stop();

    void feed(const SensorReading& reading);
    void feed_batch(const std::vector<SensorReading>& readings);

    CNNConfig& config() { return config_; }

private:
    void diagnosis_loop();
    DiagnosisResult diagnose(uint8_t pump_id, const std::vector<SensorReading>& readings);
    CNNConfig load_config(const std::string& path);

    struct BearingParams {
        double bpfi, bpfo, bsf, ftf, fr;
    };
    BearingParams compute_bearing_freqs(double rpm);
    std::vector<float> compute_fft(const std::vector<float>& signal);
    std::vector<float> compute_envelope_spectrum(const std::vector<float>& signal);
    std::vector<float> compute_order_spectrum(const std::vector<float>& signal, double rpm);
    std::vector<float> angular_resample(const std::vector<float>& signal,
        const std::vector<float>& rpm_profile, float fs);
    std::vector<float> compute_order_spectrum_resampled(const std::vector<float>& angular_signal,
        double rpm, float samples_per_rev);
    float compute_rms(const std::vector<float>& signal);
    float compute_kurtosis(const std::vector<float>& signal);
    float compute_crest_factor(const std::vector<float>& signal);
    float detect_fault_frequency(const std::vector<float>& spectrum, float target_freq, float fs, float tolerance);
    std::vector<float> cnn_forward(const std::vector<float>& input);
    std::vector<float> softmax(const std::vector<float>& logits);

    CNNConfig config_;
    DiagnosisCallback callback_;
    int interval_ms_ = 5000;
    std::atomic<bool> running_{false};
    std::thread diag_thread_;

    std::mutex buffer_mutex_;
    std::map<uint8_t, std::vector<SensorReading>> pump_buffers_;
};
