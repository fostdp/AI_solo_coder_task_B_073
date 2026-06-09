#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include <chrono>
#include <functional>

struct SensorReading {
    uint8_t pump_id;
    uint16_t sensor_id;
    uint8_t sensor_type;
    std::string location;
    float value;
    int64_t timestamp_ms;
};

struct DiagnosisResult {
    uint8_t fault_type;
    float confidence;
    uint8_t severity;
    std::vector<uint16_t> affected_sensors;
    std::string details;
};

struct PredictionResult {
    float rul_days;
    float health_index;
    float temp_change_rate;
    float vibration_trend;
    float confidence;
};

struct DiagnosisOutput {
    uint8_t pump_id;
    uint8_t fault_type;
    float confidence;
    uint8_t severity;
    std::vector<uint16_t> affected_sensors;
    std::string details;
};

struct PredictionOutput {
    uint8_t pump_id;
    float rul_days;
    float health_index;
    float temp_change_rate;
    float vibration_trend;
    float confidence;
};

struct AlertEvent {
    uint8_t pump_id;
    uint8_t alert_level;
    uint8_t fault_type;
    std::string message;
    float rul_days;
};

struct WorkOrder {
    std::string order_id;
    uint8_t pump_id;
    float rul_days;
    uint8_t fault_type;
    int priority;
    std::string description;
};

struct PumpStatus {
    uint8_t pump_id;
    std::string name;
    std::string status;
    float health_index;
    std::string fault_type;
    std::string severity;
    float rul_days;
    int64_t last_update_ms;
};

static inline std::string sensor_type_name(uint8_t type) {
    switch (type) {
        case 1: return "vibration";
        case 2: return "temperature";
        case 3: return "displacement";
        case 4: return "speed";
        case 5: return "current";
        default: return "unknown";
    }
}

static inline std::string severity_name(uint8_t sev) {
    switch (sev) {
        case 0: return "none";
        case 1: return "minor";
        case 2: return "moderate";
        case 3: return "severe";
        case 4: return "critical";
        default: return "unknown";
    }
}

static inline std::string fault_type_name(uint8_t ft) {
    switch (ft) {
        case 0: return "normal";
        case 1: return "inner_race";
        case 2: return "outer_race";
        case 3: return "rolling_element";
        case 4: return "seal_failure";
        default: return "unknown";
    }
}
