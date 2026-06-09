#include "clickhouse_writer.h"

#include <chrono>
#include <cstdio>
#include <stdexcept>
#include <thread>

#include <clickhouse/block.h>
#include <clickhouse/columns/column.h>
#include <clickhouse/columns/numeric.h>
#include <clickhouse/columns/string.h>
#include <clickhouse/columns/array.h>
#include <clickhouse/types/types.h>

ClickHouseWriter::ClickHouseWriter(const std::string& host, int port,
                                   const std::string& db,
                                   const std::string& user,
                                   const std::string& password)
    : host_(host)
    , port_(port)
    , db_(db)
    , user_(user)
    , password_(password)
    , client_(clickhouse::ClientOptions()
              .SetHost(host_)
              .SetPort(port_)
              .SetUser(user_)
              .SetPassword(password_)
              .SetDefaultDatabase(db_)) {
    ensure_connection();
}

void ClickHouseWriter::ensure_connection() {
    for (int attempt = 0; attempt < kMaxRetries; ++attempt) {
        try {
            client_.Execute("SELECT 1");
            return;
        } catch (const std::exception& e) {
            std::fprintf(stderr, "[CH] Connection attempt %d failed: %s\n",
                         attempt + 1, e.what());
            if (attempt < kMaxRetries - 1) {
                std::this_thread::sleep_for(std::chrono::milliseconds(kRetryDelayMs));
            }
        }
    }
    try {
        client_.Execute("SELECT 1");
    } catch (const std::exception& e) {
        throw std::runtime_error(std::string("ClickHouse connection failed: ") + e.what());
    }
}

void ClickHouseWriter::write_batch(const std::vector<SensorReading>& readings) {
    if (readings.empty()) return;

    auto col_pump_id = std::make_shared<clickhouse::ColumnUInt8>();
    auto col_sensor_id = std::make_shared<clickhouse::ColumnUInt16>();
    auto col_sensor_type = std::make_shared<clickhouse::ColumnUInt8>();
    auto col_location = std::make_shared<clickhouse::ColumnString>();
    auto col_value = std::make_shared<clickhouse::ColumnFloat32>();
    auto col_timestamp = std::make_shared<clickhouse::ColumnInt64>();

    for (const auto& r : readings) {
        col_pump_id->Append(r.pump_id);
        col_sensor_id->Append(r.sensor_id);
        col_sensor_type->Append(r.sensor_type);
        col_location->Append(r.location);
        col_value->Append(r.value);
        col_timestamp->Append(r.timestamp_ms);
    }

    clickhouse::Block block;
    block.AppendColumn("pump_id", col_pump_id);
    block.AppendColumn("sensor_id", col_sensor_id);
    block.AppendColumn("sensor_type", col_sensor_type);
    block.AppendColumn("location", col_location);
    block.AppendColumn("value", col_value);
    block.AppendColumn("timestamp_ms", col_timestamp);

    for (int attempt = 0; attempt < kMaxRetries; ++attempt) {
        try {
            client_.Insert("sensor_raw", block);
            return;
        } catch (const std::exception& e) {
            std::fprintf(stderr, "[CH] Write attempt %d failed: %s\n",
                         attempt + 1, e.what());
            if (attempt < kMaxRetries - 1) {
                std::this_thread::sleep_for(std::chrono::milliseconds(kRetryDelayMs));
                ensure_connection();
            }
        }
    }
    throw std::runtime_error("Failed to write batch to ClickHouse after retries");
}

std::vector<SensorDataRow> ClickHouseWriter::query_sensor_data(
    uint8_t pump_id,
    std::optional<uint16_t> sensor_id,
    int64_t from_ts,
    int64_t to_ts) {

    std::string query = "SELECT pump_id, sensor_id, sensor_type, location, value, timestamp_ms "
                        "FROM sensor_raw WHERE pump_id = " + std::to_string(pump_id);

    if (sensor_id.has_value()) {
        query += " AND sensor_id = " + std::to_string(sensor_id.value());
    }
    query += " AND timestamp_ms >= " + std::to_string(from_ts);
    query += " AND timestamp_ms <= " + std::to_string(to_ts);
    query += " ORDER BY timestamp_ms";

    std::vector<SensorDataRow> result;

    for (int attempt = 0; attempt < kMaxRetries; ++attempt) {
        try {
            client_.Select(query, [&result](const clickhouse::Block& block) {
                if (block.GetRowCount() == 0) return;

                auto col_pump_id = block[0]->As<clickhouse::ColumnUInt8>();
                auto col_sensor_id = block[1]->As<clickhouse::ColumnUInt16>();
                auto col_sensor_type = block[2]->As<clickhouse::ColumnUInt8>();
                auto col_location = block[3]->As<clickhouse::ColumnString>();
                auto col_value = block[4]->As<clickhouse::ColumnFloat32>();
                auto col_timestamp = block[5]->As<clickhouse::ColumnInt64>();

                for (size_t i = 0; i < block.GetRowCount(); ++i) {
                    SensorDataRow row;
                    row.pump_id = col_pump_id->At(i);
                    row.sensor_id = col_sensor_id->At(i);
                    row.sensor_type = col_sensor_type->At(i);
                    row.location = col_location->At(i);
                    row.value = col_value->At(i);
                    row.timestamp_ms = col_timestamp->At(i);
                    result.push_back(std::move(row));
                }
            });
            return result;
        } catch (const std::exception& e) {
            std::fprintf(stderr, "[CH] Query sensor_data attempt %d failed: %s\n",
                         attempt + 1, e.what());
            if (attempt < kMaxRetries - 1) {
                std::this_thread::sleep_for(std::chrono::milliseconds(kRetryDelayMs));
                ensure_connection();
            }
        }
    }
    throw std::runtime_error("Failed to query sensor_data from ClickHouse after retries");
}

SpectrumRow ClickHouseWriter::query_spectrum(uint8_t pump_id, uint16_t sensor_id) {
    std::string query = "SELECT fft_data, envelope_data, order_data, "
                        "dominant_freq, rms_value, peak_value, crest_factor, kurtosis, timestamp_ms "
                        "FROM spectrum_data WHERE pump_id = " + std::to_string(pump_id) +
                        " AND sensor_id = " + std::to_string(sensor_id) +
                        " ORDER BY timestamp_ms DESC LIMIT 1";

    SpectrumRow row{};
    row.dominant_freq = 0.0f;
    row.rms_value = 0.0f;
    row.peak_value = 0.0f;
    row.crest_factor = 0.0f;
    row.kurtosis = 0.0f;
    row.timestamp_ms = 0;

    for (int attempt = 0; attempt < kMaxRetries; ++attempt) {
        try {
            client_.Select(query, [&row](const clickhouse::Block& block) {
                if (block.GetRowCount() == 0) return;

                auto col_fft = block[0]->As<clickhouse::ColumnArray>();
                auto col_envelope = block[1]->As<clickhouse::ColumnArray>();
                auto col_order = block[2]->As<clickhouse::ColumnArray>();
                auto col_dom_freq = block[3]->As<clickhouse::ColumnFloat32>();
                auto col_rms = block[4]->As<clickhouse::ColumnFloat32>();
                auto col_peak = block[5]->As<clickhouse::ColumnFloat32>();
                auto col_crest = block[6]->As<clickhouse::ColumnFloat32>();
                auto col_kurtosis = block[7]->As<clickhouse::ColumnFloat32>();
                auto col_ts = block[8]->As<clickhouse::ColumnInt64>();

                auto extract_float_array = [](const std::shared_ptr<clickhouse::ColumnArray>& col, size_t row_idx) {
                    std::vector<float> vals;
                    auto arr = col->GetAsColumn(row_idx);
                    auto float_col = arr->As<clickhouse::ColumnFloat32>();
                    for (size_t j = 0; j < float_col->Size(); ++j) {
                        vals.push_back(float_col->At(j));
                    }
                    return vals;
                };

                row.fft_data = extract_float_array(col_fft, 0);
                row.envelope_data = extract_float_array(col_envelope, 0);
                row.order_data = extract_float_array(col_order, 0);
                row.dominant_freq = col_dom_freq->At(0);
                row.rms_value = col_rms->At(0);
                row.peak_value = col_peak->At(0);
                row.crest_factor = col_crest->At(0);
                row.kurtosis = col_kurtosis->At(0);
                row.timestamp_ms = col_ts->At(0);
            });
            return row;
        } catch (const std::exception& e) {
            std::fprintf(stderr, "[CH] Query spectrum attempt %d failed: %s\n",
                         attempt + 1, e.what());
            if (attempt < kMaxRetries - 1) {
                std::this_thread::sleep_for(std::chrono::milliseconds(kRetryDelayMs));
                ensure_connection();
            }
        }
    }
    throw std::runtime_error("Failed to query spectrum from ClickHouse after retries");
}

DiagnosisRow ClickHouseWriter::query_latest_diagnosis(uint8_t pump_id) {
    std::string query = "SELECT diagnosis_time_ms, fault_type, confidence, severity, "
                        "affected_sensors, details, model_version "
                        "FROM diagnosis_results WHERE pump_id = " + std::to_string(pump_id) +
                        " ORDER BY diagnosis_time_ms DESC LIMIT 1";

    DiagnosisRow row{};
    row.diagnosis_time_ms = 0;
    row.fault_type = 0;
    row.confidence = 0.0f;
    row.severity = 0;

    for (int attempt = 0; attempt < kMaxRetries; ++attempt) {
        try {
            client_.Select(query, [&row](const clickhouse::Block& block) {
                if (block.GetRowCount() == 0) return;

                auto col_time = block[0]->As<clickhouse::ColumnInt64>();
                auto col_fault = block[1]->As<clickhouse::ColumnUInt8>();
                auto col_conf = block[2]->As<clickhouse::ColumnFloat32>();
                auto col_sev = block[3]->As<clickhouse::ColumnUInt8>();
                auto col_sensors = block[4]->As<clickhouse::ColumnArray>();
                auto col_details = block[5]->As<clickhouse::ColumnString>();
                auto col_model = block[6]->As<clickhouse::ColumnString>();

                row.diagnosis_time_ms = col_time->At(0);
                row.fault_type = col_fault->At(0);
                row.confidence = col_conf->At(0);
                row.severity = col_sev->At(0);

                auto arr = col_sensors->GetAsColumn(0);
                auto uint16_col = arr->As<clickhouse::ColumnUInt16>();
                for (size_t j = 0; j < uint16_col->Size(); ++j) {
                    row.affected_sensors.push_back(uint16_col->At(j));
                }

                row.details = col_details->At(0);
                row.model_version = col_model->At(0);
            });
            return row;
        } catch (const std::exception& e) {
            std::fprintf(stderr, "[CH] Query diagnosis attempt %d failed: %s\n",
                         attempt + 1, e.what());
            if (attempt < kMaxRetries - 1) {
                std::this_thread::sleep_for(std::chrono::milliseconds(kRetryDelayMs));
                ensure_connection();
            }
        }
    }
    throw std::runtime_error("Failed to query diagnosis from ClickHouse after retries");
}

PredictionRow ClickHouseWriter::query_latest_prediction(uint8_t pump_id) {
    std::string query = "SELECT prediction_time_ms, rul_days, health_index, "
                        "temp_change_rate, vibration_trend, confidence, model_version "
                        "FROM prediction_results WHERE pump_id = " + std::to_string(pump_id) +
                        " ORDER BY prediction_time_ms DESC LIMIT 1";

    PredictionRow row{};
    row.prediction_time_ms = 0;
    row.rul_days = 0.0f;
    row.health_index = 0.0f;
    row.temp_change_rate = 0.0f;
    row.vibration_trend = 0.0f;
    row.confidence = 0.0f;

    for (int attempt = 0; attempt < kMaxRetries; ++attempt) {
        try {
            client_.Select(query, [&row](const clickhouse::Block& block) {
                if (block.GetRowCount() == 0) return;

                auto col_time = block[0]->As<clickhouse::ColumnInt64>();
                auto col_rul = block[1]->As<clickhouse::ColumnFloat32>();
                auto col_health = block[2]->As<clickhouse::ColumnFloat32>();
                auto col_temp = block[3]->As<clickhouse::ColumnFloat32>();
                auto col_vib = block[4]->As<clickhouse::ColumnFloat32>();
                auto col_conf = block[5]->As<clickhouse::ColumnFloat32>();
                auto col_model = block[6]->As<clickhouse::ColumnString>();

                row.prediction_time_ms = col_time->At(0);
                row.rul_days = col_rul->At(0);
                row.health_index = col_health->At(0);
                row.temp_change_rate = col_temp->At(0);
                row.vibration_trend = col_vib->At(0);
                row.confidence = col_conf->At(0);
                row.model_version = col_model->At(0);
            });
            return row;
        } catch (const std::exception& e) {
            std::fprintf(stderr, "[CH] Query prediction attempt %d failed: %s\n",
                         attempt + 1, e.what());
            if (attempt < kMaxRetries - 1) {
                std::this_thread::sleep_for(std::chrono::milliseconds(kRetryDelayMs));
                ensure_connection();
            }
        }
    }
    throw std::runtime_error("Failed to query prediction from ClickHouse after retries");
}

std::vector<AlertRow> ClickHouseWriter::query_active_alerts() {
    std::string query = "SELECT alert_id, pump_id, alert_time_ms, alert_level, "
                        "message, fault_type, acknowledged, power_reduced "
                        "FROM alerts WHERE acknowledged = 0 ORDER BY alert_time_ms DESC";

    std::vector<AlertRow> result;

    for (int attempt = 0; attempt < kMaxRetries; ++attempt) {
        try {
            client_.Select(query, [&result](const clickhouse::Block& block) {
                if (block.GetRowCount() == 0) return;

                auto col_id = block[0]->As<clickhouse::ColumnString>();
                auto col_pump = block[1]->As<clickhouse::ColumnUInt8>();
                auto col_time = block[2]->As<clickhouse::ColumnInt64>();
                auto col_level = block[3]->As<clickhouse::ColumnUInt8>();
                auto col_msg = block[4]->As<clickhouse::ColumnString>();
                auto col_fault = block[5]->As<clickhouse::ColumnUInt8>();
                auto col_ack = block[6]->As<clickhouse::ColumnUInt8>();
                auto col_power = block[7]->As<clickhouse::ColumnUInt8>();

                for (size_t i = 0; i < block.GetRowCount(); ++i) {
                    AlertRow row;
                    row.alert_id = col_id->At(i);
                    row.pump_id = col_pump->At(i);
                    row.alert_time_ms = col_time->At(i);
                    row.alert_level = col_level->At(i);
                    row.message = col_msg->At(i);
                    row.fault_type = col_fault->At(i);
                    row.acknowledged = col_ack->At(i);
                    row.power_reduced = col_power->At(i);
                    result.push_back(std::move(row));
                }
            });
            return result;
        } catch (const std::exception& e) {
            std::fprintf(stderr, "[CH] Query alerts attempt %d failed: %s\n",
                         attempt + 1, e.what());
            if (attempt < kMaxRetries - 1) {
                std::this_thread::sleep_for(std::chrono::milliseconds(kRetryDelayMs));
                ensure_connection();
            }
        }
    }
    throw std::runtime_error("Failed to query alerts from ClickHouse after retries");
}

void ClickHouseWriter::acknowledge_alert(const std::string& alert_id) {
    std::string query = "ALTER TABLE alerts UPDATE acknowledged = 1 WHERE alert_id = '" + alert_id + "'";

    for (int attempt = 0; attempt < kMaxRetries; ++attempt) {
        try {
            client_.Execute(query);
            return;
        } catch (const std::exception& e) {
            std::fprintf(stderr, "[CH] Acknowledge alert attempt %d failed: %s\n",
                         attempt + 1, e.what());
            if (attempt < kMaxRetries - 1) {
                std::this_thread::sleep_for(std::chrono::milliseconds(kRetryDelayMs));
                ensure_connection();
            }
        }
    }
    throw std::runtime_error("Failed to acknowledge alert in ClickHouse after retries");
}

std::vector<MaintenanceRow> ClickHouseWriter::query_maintenance_orders() {
    std::string query = "SELECT order_id, pump_id, created_time_ms, rul_days, "
                        "fault_type, description, status, priority "
                        "FROM maintenance_orders ORDER BY created_time_ms DESC";

    std::vector<MaintenanceRow> result;

    for (int attempt = 0; attempt < kMaxRetries; ++attempt) {
        try {
            client_.Select(query, [&result](const clickhouse::Block& block) {
                if (block.GetRowCount() == 0) return;

                auto col_id = block[0]->As<clickhouse::ColumnString>();
                auto col_pump = block[1]->As<clickhouse::ColumnUInt8>();
                auto col_time = block[2]->As<clickhouse::ColumnInt64>();
                auto col_rul = block[3]->As<clickhouse::ColumnFloat32>();
                auto col_fault = block[4]->As<clickhouse::ColumnUInt8>();
                auto col_desc = block[5]->As<clickhouse::ColumnString>();
                auto col_status = block[6]->As<clickhouse::ColumnString>();
                auto col_priority = block[7]->As<clickhouse::ColumnString>();

                for (size_t i = 0; i < block.GetRowCount(); ++i) {
                    MaintenanceRow row;
                    row.order_id = col_id->At(i);
                    row.pump_id = col_pump->At(i);
                    row.created_time_ms = col_time->At(i);
                    row.rul_days = col_rul->At(i);
                    row.fault_type = col_fault->At(i);
                    row.description = col_desc->At(i);
                    row.status = col_status->At(i);
                    row.priority = col_priority->At(i);
                    result.push_back(std::move(row));
                }
            });
            return result;
        } catch (const std::exception& e) {
            std::fprintf(stderr, "[CH] Query maintenance attempt %d failed: %s\n",
                         attempt + 1, e.what());
            if (attempt < kMaxRetries - 1) {
                std::this_thread::sleep_for(std::chrono::milliseconds(kRetryDelayMs));
                ensure_connection();
            }
        }
    }
    throw std::runtime_error("Failed to query maintenance orders from ClickHouse after retries");
}
