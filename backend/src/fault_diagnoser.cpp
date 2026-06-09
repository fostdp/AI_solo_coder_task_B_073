#include "fault_diagnoser.h"
#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>
#include <cstring>
#include <cassert>
#include <algorithm>
#include <numeric>
#include <complex>
#include <cmath>
#include <fstream>
#include <cstdio>

static constexpr float PI = 3.14159265358979323846f;

using json = nlohmann::json;

FaultDiagnoser::FaultDiagnoser(const std::string& config_path) {
    config_ = load_config(config_path);
}

FaultDiagnoser::~FaultDiagnoser() {
    stop();
}

CNNConfig FaultDiagnoser::load_config(const std::string& path) {
    CNNConfig cfg;

    if (path.empty()) {
        spdlog::get("diagnoser")->info("No config file, using defaults with deterministic weights");
        cfg.conv1_weights.resize(cfg.conv1_kernel_size);
        for (int k = 0; k < cfg.conv1_kernel_size; ++k) {
            cfg.conv1_weights[k] = 0.1f * std::sin(static_cast<float>(k) * 0.5f);
        }
        cfg.conv2_weights.resize(cfg.conv2_kernel_size);
        for (int k = 0; k < cfg.conv2_kernel_size; ++k) {
            cfg.conv2_weights[k] = 0.15f * std::cos(static_cast<float>(k) * 0.3f);
        }
        return cfg;
    }

    try {
        std::ifstream ifs(path);
        if (!ifs.is_open()) {
            spdlog::get("diagnoser")->warn("Cannot open config: {}, using defaults", path);
            return cfg;
        }

        json j = json::parse(ifs);

        if (j.contains("cnn")) {
            auto& cnn = j["cnn"];
            cfg.input_size = cnn.value("input_size", cfg.input_size);

            if (cnn.contains("conv1")) {
                cfg.conv1_kernel_size = cnn["conv1"].value("kernel_size", cfg.conv1_kernel_size);
                cfg.conv1_bias = cnn["conv1"].value("bias", cfg.conv1_bias);
                if (cnn["conv1"].contains("weights")) {
                    cfg.conv1_weights = cnn["conv1"]["weights"].get<std::vector<float>>();
                }
            }

            if (cnn.contains("conv2")) {
                cfg.conv2_kernel_size = cnn["conv2"].value("kernel_size", cfg.conv2_kernel_size);
                cfg.conv2_bias = cnn["conv2"].value("bias", cfg.conv2_bias);
                if (cnn["conv2"].contains("weights")) {
                    cfg.conv2_weights = cnn["conv2"]["weights"].get<std::vector<float>>();
                }
            }

            cfg.fc1_size = cnn.value("fc1_size", cfg.fc1_size);
            cfg.fc2_size = cnn.value("fc2_size", cfg.fc2_size);
            cfg.weight_scale = cnn.value("weight_scale", cfg.weight_scale);
            cfg.weight_freq = cnn.value("weight_freq", cfg.weight_freq);
        }

        if (j.contains("bearing")) {
            cfg.n_rollers = j["bearing"].value("n_rollers", cfg.n_rollers);
            cfg.d_roller = j["bearing"].value("d_roller", cfg.d_roller);
            cfg.d_pitch = j["bearing"].value("d_pitch", cfg.d_pitch);
            cfg.contact_angle_deg = j["bearing"].value("contact_angle_deg", cfg.contact_angle_deg);
        }

        if (j.contains("signal_processing")) {
            auto& sp = j["signal_processing"];
            cfg.sampling_rate = sp.value("sampling_rate", cfg.sampling_rate);
            cfg.envelope_alpha = sp.value("envelope_alpha", cfg.envelope_alpha);
            cfg.samples_per_rev = sp.value("samples_per_rev", cfg.samples_per_rev);
            cfg.min_samples = sp.value("min_samples", cfg.min_samples);
            cfg.max_buffer = sp.value("max_buffer", cfg.max_buffer);
            cfg.fault_freq_tolerance = sp.value("fault_freq_tolerance", cfg.fault_freq_tolerance);
            cfg.max_harmonic = sp.value("max_harmonic", cfg.max_harmonic);
        }

        if (j.contains("fusion")) {
            cfg.cnn_weight = j["fusion"].value("cnn_weight", cfg.cnn_weight);
            cfg.feature_weight = j["fusion"].value("feature_weight", cfg.feature_weight);
            cfg.low_confidence_threshold = j["fusion"].value("low_confidence_threshold", cfg.low_confidence_threshold);
        }

        if (j.contains("severity")) {
            if (j["severity"].contains("rms_thresholds"))
                cfg.severity_rms_thresholds = j["severity"]["rms_thresholds"].get<std::vector<float>>();
            if (j["severity"].contains("confidence_thresholds"))
                cfg.severity_conf_thresholds = j["severity"]["confidence_thresholds"].get<std::vector<float>>();
        }

        if (j.contains("seal_detection")) {
            cfg.seal_temp_threshold = j["seal_detection"].value("temperature_threshold", cfg.seal_temp_threshold);
            cfg.seal_temp_range = j["seal_detection"].value("temperature_range", cfg.seal_temp_range);
            cfg.seal_kurtosis_threshold = j["seal_detection"].value("kurtosis_threshold", cfg.seal_kurtosis_threshold);
            cfg.seal_kurtosis_range = j["seal_detection"].value("kurtosis_range", cfg.seal_kurtosis_range);
        }

        if (cfg.conv1_weights.empty()) {
            cfg.conv1_weights.resize(cfg.conv1_kernel_size);
            for (int k = 0; k < cfg.conv1_kernel_size; ++k) {
                cfg.conv1_weights[k] = cfg.weight_scale * std::sin(static_cast<float>(k) * 0.5f);
            }
        }
        if (cfg.conv2_weights.empty()) {
            cfg.conv2_weights.resize(cfg.conv2_kernel_size);
            for (int k = 0; k < cfg.conv2_kernel_size; ++k) {
                cfg.conv2_weights[k] = cfg.weight_scale * 1.5f * std::cos(static_cast<float>(k) * 0.3f);
            }
        }

        spdlog::get("diagnoser")->info("Config loaded from {}: input={}, conv1={}, conv2={}, fc1={}, fc2={}",
            path, cfg.input_size, cfg.conv1_kernel_size, cfg.conv2_kernel_size,
            cfg.fc1_size, cfg.fc2_size);
    } catch (const std::exception& e) {
        spdlog::get("diagnoser")->warn("Config parse error: {}, using defaults", e.what());
    }

    return cfg;
}

void FaultDiagnoser::start(int interval_ms, DiagnosisCallback callback) {
    interval_ms_ = interval_ms;
    callback_ = std::move(callback);
    running_.store(true);
    diag_thread_ = std::thread(&FaultDiagnoser::diagnosis_loop, this);
    spdlog::get("diagnoser")->info("Started with interval={}ms", interval_ms);
}

void FaultDiagnoser::stop() {
    running_.store(false);
    if (diag_thread_.joinable()) {
        diag_thread_.join();
    }
    spdlog::get("diagnoser")->info("Stopped");
}

void FaultDiagnoser::feed(const SensorReading& reading) {
    std::lock_guard<std::mutex> lock(buffer_mutex_);
    auto& buf = pump_buffers_[reading.pump_id];
    buf.push_back(reading);
    if (static_cast<int>(buf.size()) > config_.max_buffer) {
        buf.erase(buf.begin(), buf.begin() + (buf.size() - config_.max_buffer));
    }
}

void FaultDiagnoser::feed_batch(const std::vector<SensorReading>& readings) {
    std::lock_guard<std::mutex> lock(buffer_mutex_);
    for (const auto& r : readings) {
        auto& buf = pump_buffers_[r.pump_id];
        buf.push_back(r);
        if (static_cast<int>(buf.size()) > config_.max_buffer) {
            buf.erase(buf.begin(), buf.begin() + (buf.size() - config_.max_buffer));
        }
    }
}

void FaultDiagnoser::diagnosis_loop() {
    while (running_.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(interval_ms_));
        if (!running_.load()) break;

        std::map<uint8_t, std::vector<SensorReading>> snapshot;
        {
            std::lock_guard<std::mutex> lock(buffer_mutex_);
            for (auto& [pump_id, readings] : pump_buffers_) {
                if (readings.size() >= 30) {
                    snapshot[pump_id] = readings;
                    readings.clear();
                }
            }
        }

        for (auto& [pump_id, readings] : snapshot) {
            try {
                auto result = diagnose(pump_id, readings);
                if (callback_) {
                    callback_(pump_id, result);
                }
            } catch (const std::exception& e) {
                spdlog::get("diagnoser")->error("Diagnosis error pump {}: {}", pump_id, e.what());
            }
        }
    }
}

FaultDiagnoser::BearingParams FaultDiagnoser::compute_bearing_freqs(double rpm) {
    BearingParams p;
    p.fr = rpm / 60.0;
    double cos_a = std::cos(config_.contact_angle_deg * PI / 180.0);
    p.bpfi = (config_.n_rollers / 2.0) * (1.0 + config_.d_roller / config_.d_pitch * cos_a) * p.fr;
    p.bpfo = (config_.n_rollers / 2.0) * (1.0 - config_.d_roller / config_.d_pitch * cos_a) * p.fr;
    p.bsf = (config_.d_pitch / (2.0 * config_.d_roller)) * (1.0 - std::pow(config_.d_roller / config_.d_pitch * cos_a, 2)) * p.fr;
    p.ftf = 0.5 * (1.0 - config_.d_roller / config_.d_pitch * cos_a) * p.fr;
    return p;
}

std::vector<float> FaultDiagnoser::compute_fft(const std::vector<float>& signal) {
    size_t n = signal.size();
    size_t m = 1;
    while (m < n) m <<= 1;

    std::vector<std::complex<float>> x(m, {0.0f, 0.0f});
    for (size_t i = 0; i < n; ++i) x[i] = {signal[i], 0.0f};

    for (size_t len = 2; len <= m; len <<= 1) {
        float angle = -2.0f * PI / static_cast<float>(len);
        std::complex<float> wlen(std::cos(angle), std::sin(angle));
        for (size_t i = 0; i < m; i += len) {
            std::complex<float> w(1.0f, 0.0f);
            for (size_t j = 0; j < len / 2; ++j) {
                auto u = x[i + j];
                auto v = x[i + j + len / 2] * w;
                x[i + j] = u + v;
                x[i + j + len / 2] = u - v;
                w *= wlen;
            }
        }
    }

    std::vector<float> magnitude(m / 2);
    for (size_t i = 0; i < m / 2; ++i) {
        magnitude[i] = std::abs(x[i]) / static_cast<float>(n);
    }
    return magnitude;
}

std::vector<float> FaultDiagnoser::compute_envelope_spectrum(const std::vector<float>& signal) {
    size_t n = signal.size();
    std::vector<float> rectified(n);
    for (size_t i = 0; i < n; ++i) {
        rectified[i] = std::abs(signal[i]);
    }

    std::vector<float> lowpass(n);
    lowpass[0] = rectified[0];
    for (size_t i = 1; i < n; ++i) {
        lowpass[i] = config_.envelope_alpha * rectified[i] + (1.0f - config_.envelope_alpha) * lowpass[i - 1];
    }

    std::vector<float> analytic(n, 0.0f);
    for (size_t i = 0; i < n; ++i) {
        analytic[i] = signal[i] - lowpass[i];
    }

    return compute_fft(analytic);
}

std::vector<float> FaultDiagnoser::compute_order_spectrum(const std::vector<float>& signal, double rpm) {
    auto spectrum = compute_fft(signal);
    double fr = rpm / 60.0;
    if (fr < 1.0) return spectrum;

    size_t n = spectrum.size();
    std::vector<float> orders(n);
    float df = config_.sampling_rate / static_cast<float>(2 * n);

    for (size_t i = 0; i < n; ++i) {
        float freq = static_cast<float>(i) * df;
        float order = static_cast<float>(freq / fr);
        orders[i] = (order < 20.0f) ? spectrum[i] : 0.0f;
    }
    return orders;
}

std::vector<float> FaultDiagnoser::angular_resample(const std::vector<float>& signal,
    const std::vector<float>& rpm_profile, float fs) {
    if (signal.empty() || rpm_profile.empty()) return signal;

    size_t n = signal.size();
    size_t n_rpm = rpm_profile.size();

    std::vector<double> inst_phase(n);
    double phase = 0.0;
    for (size_t i = 0; i < n; ++i) {
        size_t rpm_idx = std::min(static_cast<size_t>(i * n_rpm / n), n_rpm - 1);
        double fr = rpm_profile[rpm_idx] / 60.0;
        double dt = 1.0 / static_cast<double>(fs);
        phase += 2.0 * PI * fr * dt;
        inst_phase[i] = phase;
    }

    double total_phase = inst_phase.back();
    double total_revs = total_phase / (2.0 * PI);
    float spr = static_cast<float>(config_.samples_per_rev);
    size_t n_angular = static_cast<size_t>(total_revs * spr);
    if (n_angular < 64) n_angular = 64;
    if (n_angular > 8192) n_angular = 8192;

    std::vector<float> resampled(n_angular);
    double phase_step = total_phase / static_cast<double>(n_angular);

    size_t src_idx = 0;
    for (size_t i = 0; i < n_angular; ++i) {
        double target_phase = static_cast<double>(i) * phase_step;
        while (src_idx < n - 1 && inst_phase[src_idx + 1] < target_phase) {
            src_idx++;
        }
        if (src_idx >= n - 1) {
            resampled[i] = signal[n - 1];
            continue;
        }
        double phase_diff = inst_phase[src_idx + 1] - inst_phase[src_idx];
        if (phase_diff < 1e-10) {
            resampled[i] = signal[src_idx];
            continue;
        }
        double frac = (target_phase - inst_phase[src_idx]) / phase_diff;
        frac = std::max(0.0, std::min(1.0, frac));
        float y0 = signal[src_idx];
        float y1 = signal[src_idx + 1];
        resampled[i] = static_cast<float>(y0 + frac * (y1 - y0));
    }

    return resampled;
}

std::vector<float> FaultDiagnoser::compute_order_spectrum_resampled(
    const std::vector<float>& angular_signal, double rpm, float samples_per_rev) {
    auto spectrum = compute_fft(angular_signal);
    size_t n = spectrum.size();
    float d_order = samples_per_rev / static_cast<float>(2 * n);
    std::vector<float> orders(n);
    for (size_t i = 0; i < n; ++i) {
        float order = static_cast<float>(i) * d_order;
        orders[i] = (order < 20.0f) ? spectrum[i] : 0.0f;
    }
    return orders;
}

float FaultDiagnoser::compute_rms(const std::vector<float>& signal) {
    if (signal.empty()) return 0.0f;
    float sum = 0.0f;
    for (float v : signal) sum += v * v;
    return std::sqrt(sum / static_cast<float>(signal.size()));
}

float FaultDiagnoser::compute_kurtosis(const std::vector<float>& signal) {
    if (signal.size() < 4) return 0.0f;
    float n = static_cast<float>(signal.size());
    float mean = std::accumulate(signal.begin(), signal.end(), 0.0f) / n;
    float m2 = 0.0f, m4 = 0.0f;
    for (float v : signal) {
        float d = v - mean;
        m2 += d * d;
        m4 += d * d * d * d;
    }
    m2 /= n; m4 /= n;
    if (m2 < 1e-10f) return 0.0f;
    return (m4 / (m2 * m2)) - 3.0f;
}

float FaultDiagnoser::compute_crest_factor(const std::vector<float>& signal) {
    if (signal.empty()) return 0.0f;
    float peak = 0.0f;
    for (float v : signal) peak = std::max(peak, std::abs(v));
    float rms = compute_rms(signal);
    if (rms < 1e-10f) return 0.0f;
    return peak / rms;
}

float FaultDiagnoser::detect_fault_frequency(const std::vector<float>& spectrum,
    float target_freq, float fs, float tolerance) {
    if (spectrum.empty()) return 0.0f;
    float df = fs / static_cast<float>(2 * spectrum.size());
    float max_energy = 0.0f;
    float total_energy = 0.0f;

    for (size_t i = 0; i < spectrum.size(); ++i) {
        float freq = static_cast<float>(i) * df;
        total_energy += spectrum[i] * spectrum[i];
        if (std::abs(freq - target_freq) <= tolerance) {
            float energy = spectrum[i] * spectrum[i];
            for (int h = 2; h <= config_.max_harmonic; ++h) {
                float hfreq = target_freq * static_cast<float>(h);
                float hi = hfreq / df;
                if (hi < spectrum.size()) {
                    size_t idx = static_cast<size_t>(hi);
                    energy += spectrum[idx] * spectrum[idx];
                }
            }
            max_energy += energy;
        }
    }
    if (total_energy < 1e-10f) return 0.0f;
    return max_energy / total_energy;
}

std::vector<float> FaultDiagnoser::cnn_forward(const std::vector<float>& input) {
    size_t input_size = static_cast<size_t>(config_.input_size);
    std::vector<float> padded(input_size, 0.0f);
    size_t copy_len = std::min(input.size(), input_size);
    std::copy(input.begin(), input.begin() + copy_len, padded.begin());

    std::vector<float> conv1_out(input_size - config_.conv1_kernel_size + 1);
    for (size_t i = 0; i < conv1_out.size(); ++i) {
        float sum = config_.conv1_bias;
        for (int k = 0; k < config_.conv1_kernel_size; ++k) {
            float w = (static_cast<size_t>(k) < config_.conv1_weights.size())
                ? config_.conv1_weights[k] * std::sin(static_cast<float>(k) * 0.5f + static_cast<float>(i) * config_.weight_freq)
                : config_.weight_scale * std::sin(static_cast<float>(k) * 0.5f + static_cast<float>(i) * config_.weight_freq);
            sum += padded[i + k] * w;
        }
        conv1_out[i] = std::max(0.0f, sum);
    }

    size_t pool1_size = conv1_out.size() / 2;
    std::vector<float> pool1(pool1_size);
    for (size_t i = 0; i < pool1_size; ++i) {
        pool1[i] = std::max(conv1_out[2 * i], conv1_out[2 * i + 1]);
    }

    size_t conv2_kern = static_cast<size_t>(config_.conv2_kernel_size);
    if (pool1.size() <= conv2_kern) {
        return std::vector<float>(config_.fc2_size, 0.2f);
    }
    std::vector<float> conv2_out(pool1.size() - conv2_kern + 1);
    for (size_t i = 0; i < conv2_out.size(); ++i) {
        float sum = config_.conv2_bias;
        for (size_t k = 0; k < conv2_kern; ++k) {
            float w = (k < config_.conv2_weights.size())
                ? config_.conv2_weights[k] * std::cos(static_cast<float>(k) * 0.3f + static_cast<float>(i) * 0.2f)
                : config_.weight_scale * 1.5f * std::cos(static_cast<float>(k) * 0.3f + static_cast<float>(i) * 0.2f);
            sum += pool1[i + k] * w;
        }
        conv2_out[i] = std::max(0.0f, sum);
    }

    size_t pool2_size = conv2_out.size() / 2;
    std::vector<float> pool2(pool2_size);
    for (size_t i = 0; i < pool2_size; ++i) {
        size_t idx1 = 2 * i;
        size_t idx2 = 2 * i + 1;
        pool2[i] = (idx2 < conv2_out.size()) ? std::max(conv2_out[idx1], conv2_out[idx2]) : conv2_out[idx1];
    }

    size_t fc1_size = static_cast<size_t>(config_.fc1_size);
    std::vector<float> fc1(fc1_size, 0.0f);
    for (size_t i = 0; i < fc1_size; ++i) {
        float sum = 0.0f;
        for (size_t j = 0; j < pool2.size(); ++j) {
            float w = config_.weight_scale * std::sin(static_cast<float>(i * j + i + j) * config_.weight_freq);
            sum += pool2[j] * w;
        }
        fc1[i] = std::max(0.0f, sum);
    }

    std::vector<float> fc2(config_.fc2_size, 0.0f);
    for (int i = 0; i < config_.fc2_size; ++i) {
        float sum = 0.0f;
        for (size_t j = 0; j < fc1_size; ++j) {
            float w = config_.weight_scale * 2.0f * std::sin(static_cast<float>(i * j + i) * 0.15f);
            sum += fc1[j] * w;
        }
        fc2[i] = sum;
    }

    return fc2;
}

std::vector<float> FaultDiagnoser::softmax(const std::vector<float>& logits) {
    float max_val = *std::max_element(logits.begin(), logits.end());
    std::vector<float> exp_vals(logits.size());
    float sum = 0.0f;
    for (size_t i = 0; i < logits.size(); ++i) {
        exp_vals[i] = std::exp(logits[i] - max_val);
        sum += exp_vals[i];
    }
    for (float& v : exp_vals) v /= sum;
    return exp_vals;
}

DiagnosisResult FaultDiagnoser::diagnose(uint8_t pump_id, const std::vector<SensorReading>& readings) {
    DiagnosisResult result;
    result.fault_type = 0;
    result.confidence = 0.0f;
    result.severity = 0;
    result.details = "";

    std::vector<float> vibration_signal;
    std::vector<float> rpm_profile;
    float avg_temp = 0.0f;
    int temp_count = 0;
    float avg_speed = 0.0f;
    int speed_count = 0;

    for (const auto& r : readings) {
        if (r.sensor_type == 1) {
            vibration_signal.push_back(r.value);
        } else if (r.sensor_type == 2) {
            avg_temp += r.value;
            temp_count++;
        } else if (r.sensor_type == 4) {
            avg_speed += r.value;
            speed_count++;
            rpm_profile.push_back(r.value);
        }
    }

    if (temp_count > 0) avg_temp /= temp_count;
    if (speed_count > 0) avg_speed /= speed_count;

    if (rpm_profile.empty() && avg_speed > 0) {
        rpm_profile.assign(vibration_signal.size(), avg_speed);
    }

    if (vibration_signal.size() < static_cast<size_t>(config_.min_samples)) {
        result.fault_type = 0;
        result.confidence = 0.3f;
        result.severity = 0;
        result.details = "Insufficient vibration data for reliable diagnosis";
        return result;
    }

    if (vibration_signal.size() > static_cast<size_t>(config_.max_buffer)) {
        vibration_signal.erase(vibration_signal.begin(),
            vibration_signal.begin() + (vibration_signal.size() - config_.max_buffer));
    }

    float rms = compute_rms(vibration_signal);
    float kurt = compute_kurtosis(vibration_signal);
    float crest = compute_crest_factor(vibration_signal);

    auto bearing = compute_bearing_freqs(avg_speed > 0 ? avg_speed : config_.base_rpm);
    auto envelope = compute_envelope_spectrum(vibration_signal);

    std::vector<float> orders;
    if (!rpm_profile.empty()) {
        auto angular_signal = angular_resample(vibration_signal, rpm_profile, config_.sampling_rate);
        float spr = static_cast<float>(config_.samples_per_rev);
        orders = compute_order_spectrum_resampled(angular_signal,
            avg_speed > 0 ? avg_speed : config_.base_rpm, spr);
    } else {
        orders = compute_order_spectrum(vibration_signal, avg_speed > 0 ? avg_speed : config_.base_rpm);
    }

    float bpfi_energy = detect_fault_frequency(envelope, static_cast<float>(bearing.bpfi),
        config_.sampling_rate, config_.fault_freq_tolerance);
    float bpfo_energy = detect_fault_frequency(envelope, static_cast<float>(bearing.bpfo),
        config_.sampling_rate, config_.fault_freq_tolerance);
    float bsf_energy = detect_fault_frequency(envelope, static_cast<float>(bearing.bsf),
        config_.sampling_rate, config_.fault_freq_tolerance);

    float seal_indicator = 0.0f;
    if (avg_temp > config_.seal_temp_threshold) {
        seal_indicator += (avg_temp - config_.seal_temp_threshold) / config_.seal_temp_range;
    }
    if (kurt > config_.seal_kurtosis_threshold) {
        seal_indicator += (kurt - config_.seal_kurtosis_threshold) / config_.seal_kurtosis_range;
    }

    std::vector<float> cnn_input(config_.input_size, 0.0f);
    cnn_input[0] = rms / 5.0f;
    cnn_input[1] = std::min(kurt / 10.0f, 1.0f);
    cnn_input[2] = std::min(crest / 10.0f, 1.0f);
    cnn_input[3] = std::min(bpfi_energy * 5.0f, 1.0f);
    cnn_input[4] = std::min(bpfo_energy * 5.0f, 1.0f);
    cnn_input[5] = std::min(bsf_energy * 5.0f, 1.0f);
    cnn_input[6] = std::min(seal_indicator, 1.0f);
    cnn_input[7] = std::min(avg_temp / 100.0f, 1.0f);
    for (size_t i = 0; i < 32 && i < envelope.size(); ++i) {
        cnn_input[8 + i] = std::min(envelope[i] * 2.0f, 1.0f);
    }
    for (size_t i = 0; i < 24 && i < orders.size(); ++i) {
        cnn_input[40 + i] = std::min(orders[i] * 2.0f, 1.0f);
    }

    auto logits = cnn_forward(cnn_input);
    auto probs = softmax(logits);

    float feature_scores[5] = {
        1.0f - std::min(rms / 5.0f, 1.0f),
        bpfi_energy,
        bpfo_energy,
        bsf_energy,
        seal_indicator * 0.5f
    };

    float combined[5];
    for (int i = 0; i < 5; ++i) {
        combined[i] = config_.cnn_weight * probs[i] + config_.feature_weight * feature_scores[i];
    }

    size_t final_class = 0;
    float final_conf = combined[0];
    for (size_t i = 1; i < 5; ++i) {
        if (combined[i] > final_conf) {
            final_conf = combined[i];
            final_class = i;
        }
    }

    if (final_conf < config_.low_confidence_threshold) {
        final_class = 0;
        final_conf = 1.0f - final_conf;
    }

    result.fault_type = static_cast<uint8_t>(final_class);
    result.confidence = std::min(final_conf, 1.0f);

    if (result.fault_type == 0) {
        result.severity = 0;
    } else if (rms < config_.severity_rms_thresholds[0] && result.confidence < config_.severity_conf_thresholds[0]) {
        result.severity = 1;
    } else if (rms < config_.severity_rms_thresholds[1] && result.confidence < config_.severity_conf_thresholds[1]) {
        result.severity = 2;
    } else if (rms < config_.severity_rms_thresholds[2] || result.confidence < config_.severity_conf_thresholds[2]) {
        result.severity = 3;
    } else {
        result.severity = 4;
    }

    for (const auto& r : readings) {
        bool affected = false;
        if (result.fault_type == 1 && (r.location.find("bearing_de") != std::string::npos ||
            r.location.find("inner") != std::string::npos)) {
            affected = true;
        } else if (result.fault_type == 2 && (r.location.find("bearing_de") != std::string::npos ||
            r.location.find("outer") != std::string::npos)) {
            affected = true;
        } else if (result.fault_type == 3 && r.location.find("bearing") != std::string::npos) {
            affected = true;
        } else if (result.fault_type == 4 && r.location.find("seal") != std::string::npos) {
            affected = true;
        }
        if (affected && std::find(result.affected_sensors.begin(),
            result.affected_sensors.end(), r.sensor_id) == result.affected_sensors.end()) {
            result.affected_sensors.push_back(r.sensor_id);
        }
    }

    static const char* fault_names[] = {"normal", "inner_race", "outer_race", "rolling_element", "seal_failure"};
    static const char* severity_names[] = {"none", "minor", "moderate", "severe", "critical"};
    char detail_buf[256];
    std::snprintf(detail_buf, sizeof(detail_buf),
        "Fault: %s, Severity: %s, Confidence: %.2f, RMS: %.2f, Kurtosis: %.2f, BPFI_E: %.3f, BPFO_E: %.3f, BSF_E: %.3f",
        fault_names[result.fault_type], severity_names[result.severity], result.confidence,
        rms, kurt, bpfi_energy, bpfo_energy, bsf_energy);
    result.details = detail_buf;

    return result;
}
