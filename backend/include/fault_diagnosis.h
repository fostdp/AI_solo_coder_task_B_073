#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include <map>
#include <cmath>
#include <complex>
#include <algorithm>
#include <numeric>

struct DiagnosisResult {
    uint8_t fault_type;
    float confidence;
    uint8_t severity;
    std::vector<uint16_t> affected_sensors;
    std::string details;
};

class FaultDiagnosis {
public:
    FaultDiagnosis();
    DiagnosisResult diagnose(uint8_t pump_id, const std::vector<struct SensorReading>& readings);

private:
    struct BearingParams {
        double bpfi;
        double bpfo;
        double bsf;
        double ftf;
        double fr;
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
    std::vector<float> bandpass_filter(const std::vector<float>& signal, float low_freq, float high_freq, float fs);
    float detect_fault_frequency(const std::vector<float>& spectrum, float target_freq, float fs, float tolerance);
    std::vector<float> cnn_forward(const std::vector<float>& input);
    std::vector<float> softmax(const std::vector<float>& logits);

    double base_rpm_ = 1490.0;
    float sampling_rate_ = 1000.0f;
    std::map<uint8_t, std::vector<float>> vibration_buffer_;
    static constexpr size_t MIN_SAMPLES = 256;
    static constexpr size_t MAX_BUFFER = 1024;
};
