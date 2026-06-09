#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <clickhouse/client.h>

struct SensorDataRow {
    uint8_t pump_id;
    uint16_t sensor_id;
    uint8_t sensor_type;
    std::string location;
    float value;
    int64_t timestamp_ms;
};

struct SpectrumRow {
    std::vector<float> fft_data;
    std::vector<float> envelope_data;
    std::vector<float> order_data;
    float dominant_freq;
    float rms_value;
    float peak_value;
    float crest_factor;
    float kurtosis;
    int64_t timestamp_ms;
};

struct DiagnosisRow {
    int64_t diagnosis_time_ms;
    uint8_t fault_type;
    float confidence;
    uint8_t severity;
    std::vector<uint16_t> affected_sensors;
    std::string details;
    std::string model_version;
};

struct PredictionRow {
    int64_t prediction_time_ms;
    float rul_days;
    float health_index;
    float temp_change_rate;
    float vibration_trend;
    float confidence;
    std::string model_version;
};

struct AlertRow {
    std::string alert_id;
    uint8_t pump_id;
    int64_t alert_time_ms;
    uint8_t alert_level;
    std::string message;
    uint8_t fault_type;
    uint8_t acknowledged;
    uint8_t power_reduced;
};

struct MaintenanceRow {
    std::string order_id;
    uint8_t pump_id;
    int64_t created_time_ms;
    float rul_days;
    uint8_t fault_type;
    std::string description;
    std::string status;
    std::string priority;
};

struct SensorReading {
    uint8_t pump_id;
    uint16_t sensor_id;
    uint8_t sensor_type;
    std::string location;
    float value;
    int64_t timestamp_ms;
};

class ClickHouseWriter {
public:
    ClickHouseWriter(const std::string& host, int port,
                     const std::string& db,
                     const std::string& user,
                     const std::string& password);

    void write_batch(const std::vector<SensorReading>& readings);

    std::vector<SensorDataRow> query_sensor_data(
        uint8_t pump_id,
        std::optional<uint16_t> sensor_id,
        int64_t from_ts,
        int64_t to_ts);

    SpectrumRow query_spectrum(uint8_t pump_id, uint16_t sensor_id);

    DiagnosisRow query_latest_diagnosis(uint8_t pump_id);

    PredictionRow query_latest_prediction(uint8_t pump_id);

    std::vector<AlertRow> query_active_alerts();

    void acknowledge_alert(const std::string& alert_id);

    std::vector<MaintenanceRow> query_maintenance_orders();

private:
    void ensure_connection();

    std::string host_;
    int port_;
    std::string db_;
    std::string user_;
    std::string password_;

    clickhouse::Client client_;
    static constexpr int kMaxRetries = 3;
    static constexpr int kRetryDelayMs = 1000;
};
