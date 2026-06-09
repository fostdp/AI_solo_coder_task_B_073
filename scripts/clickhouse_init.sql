CREATE DATABASE IF NOT EXISTS pump_monitor;

USE pump_monitor;

CREATE TABLE IF NOT EXISTS sensor_raw
(
    pump_id        UInt8,
    sensor_id      UInt16,
    sensor_type    Enum8('vibration' = 1, 'temperature' = 2, 'displacement' = 3, 'speed' = 4, 'current' = 5),
    location       Enum16(
        'bearing_de_inner' = 1, 'bearing_de_outer' = 2, 'bearing_de_rolling' = 3,
        'bearing_nde_inner' = 4, 'bearing_nde_outer' = 5, 'bearing_nde_rolling' = 6,
        'seal_primary' = 7, 'seal_secondary' = 8, 'seal_leakage' = 9,
        'motor_stator_a' = 10, 'motor_stator_b' = 11, 'motor_stator_c' = 12,
        'motor_rotor' = 13, 'motor_bearing_de' = 14, 'motor_bearing_nde' = 15,
        'flywheel_hub' = 16, 'flywheel_rim' = 17, 'flywheel_shaft' = 18,
        'casing_inlet' = 19, 'casing_outlet' = 20, 'casing_mid' = 21,
        'impeller_front' = 22, 'impeller_back' = 23, 'shaft_mid' = 24
    ),
    value          Float32,
    quality        UInt8 DEFAULT 0,
    timestamp      DateTime64(3, 'UTC'),
    received_at    DateTime64(3, 'UTC') DEFAULT now64(3)
)
ENGINE = MergeTree()
PARTITION BY toYYYYMM(timestamp)
ORDER BY (pump_id, sensor_id, timestamp)
TTL timestamp + INTERVAL 90 DAY
SETTINGS index_granularity = 8192;

CREATE TABLE IF NOT EXISTS vibration_spectrum
(
    pump_id        UInt8,
    sensor_id      UInt16,
    fft_data       Array(Float32),
    envelope_data  Array(Float32),
    order_data     Array(Float32),
    dominant_freq  Float32,
    rms_value      Float32,
    peak_value     Float32,
    crest_factor   Float32,
    kurtosis       Float32,
    timestamp      DateTime64(3, 'UTC')
)
ENGINE = MergeTree()
PARTITION BY toYYYYMM(timestamp)
ORDER BY (pump_id, sensor_id, timestamp)
TTL timestamp + INTERVAL 30 DAY
SETTINGS index_granularity = 8192;

CREATE TABLE IF NOT EXISTS fault_diagnosis
(
    pump_id        UInt8,
    diagnosis_time DateTime64(3, 'UTC'),
    fault_type     Enum8('normal' = 0, 'inner_race' = 1, 'outer_race' = 2, 'rolling_element' = 3, 'seal_failure' = 4),
    confidence     Float32,
    severity       Enum8('none' = 0, 'minor' = 1, 'moderate' = 2, 'severe' = 3, 'critical' = 4),
    affected_sensors Array(UInt16),
    details        String DEFAULT '',
    model_version  String DEFAULT 'cnn_v1'
)
ENGINE = MergeTree()
PARTITION BY toYYYYMM(diagnosis_time)
ORDER BY (pump_id, diagnosis_time)
TTL diagnosis_time + INTERVAL 180 DAY
SETTINGS index_granularity = 8192;

CREATE TABLE IF NOT EXISTS degradation_prediction
(
    pump_id            UInt8,
    prediction_time    DateTime64(3, 'UTC'),
    rul_days           Float32,
    health_index       Float32,
    temp_change_rate   Float32,
    vibration_trend    Float32,
    confidence         Float32,
    model_version      String DEFAULT 'exp_smooth_v1'
)
ENGINE = MergeTree()
PARTITION BY toYYYYMM(prediction_time)
ORDER BY (pump_id, prediction_time)
TTL prediction_time + INTERVAL 365 DAY
SETTINGS index_granularity = 8192;

CREATE TABLE IF NOT EXISTS alerts
(
    alert_id       UUID DEFAULT generateUUIDv4(),
    pump_id        UInt8,
    alert_time     DateTime64(3, 'UTC'),
    alert_level    Enum8('level1_vibration' = 1, 'level2_fault' = 2),
    message        String,
    fault_type     Nullable(Enum8('normal' = 0, 'inner_race' = 1, 'outer_race' = 2, 'rolling_element' = 3, 'seal_failure' = 4)),
    acknowledged   UInt8 DEFAULT 0,
    power_reduced  UInt8 DEFAULT 0,
    mqtt_published UInt8 DEFAULT 0
)
ENGINE = MergeTree()
PARTITION BY toYYYYMM(alert_time)
ORDER BY (pump_id, alert_time)
TTL alert_time + INTERVAL 365 DAY
SETTINGS index_granularity = 8192;

CREATE TABLE IF NOT EXISTS maintenance_orders
(
    order_id       UUID DEFAULT generateUUIDv4(),
    pump_id        UInt8,
    created_time   DateTime64(3, 'UTC'),
    rul_days       Float32,
    fault_type     Nullable(Enum8('normal' = 0, 'inner_race' = 1, 'outer_race' = 2, 'rolling_element' = 3, 'seal_failure' = 4)),
    description    String,
    status         Enum8('pending' = 0, 'approved' = 1, 'in_progress' = 2, 'completed' = 3),
    priority       Enum8('low' = 0, 'medium' = 1, 'high' = 2, 'critical' = 3)
)
ENGINE = MergeTree()
PARTITION BY toYYYYMM(created_time)
ORDER BY (pump_id, created_time)
TTL created_time + INTERVAL 365 DAY
SETTINGS index_granularity = 8192;

CREATE MATERIALIZED VIEW IF NOT EXISTS mv_vibration_stats
TO sensor_raw AS
SELECT
    pump_id,
    sensor_id,
    sensor_type,
    location,
    sqrt(avg(value * value)) AS value,
    quality,
    toStartOfMinute(timestamp) AS timestamp,
    now64(3) AS received_at
FROM sensor_raw
WHERE sensor_type = 'vibration'
GROUP BY pump_id, sensor_id, sensor_type, location, quality, toStartOfMinute(timestamp);

CREATE MATERIALIZED VIEW IF NOT EXISTS mv_temperature_stats
ENGINE = AggregatingMergeTree()
PARTITION BY toYYYYMM(timestamp)
ORDER BY (pump_id, sensor_id, timestamp)
AS
SELECT
    pump_id,
    sensor_id,
    toStartOfMinute(timestamp) AS timestamp,
    avgState(value)    AS avg_temp,
    maxState(value)    AS max_temp,
    minState(value)    AS min_temp,
    quantileState(0.95)(value) AS p95_temp
FROM sensor_raw
WHERE sensor_type = 'temperature'
GROUP BY pump_id, sensor_id, toStartOfMinute(timestamp);

CREATE VIEW IF NOT EXISTS v_current_health AS
SELECT
    d.pump_id,
    d.prediction_time,
    d.rul_days,
    d.health_index,
    f.fault_type,
    f.severity,
    f.confidence AS fault_confidence
FROM degradation_prediction d
LEFT JOIN fault_diagnosis f ON d.pump_id = f.pump_id
    AND f.diagnosis_time >= d.prediction_time - INTERVAL 5 MINUTE
    AND f.diagnosis_time <= d.prediction_time + INTERVAL 5 MINUTE
ORDER BY d.pump_id, d.prediction_time DESC;

CREATE VIEW IF NOT EXISTS v_active_alerts AS
SELECT * FROM alerts
WHERE acknowledged = 0
ORDER BY alert_time DESC;
