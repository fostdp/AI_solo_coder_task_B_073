#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <queue>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include <nlohmann/json.hpp>
#include <uWebSockets/App.h>

#include "udp_receiver.h"
#include "clickhouse_writer.h"
#include "fault_diagnosis.h"
#include "degradation_predictor.h"
#include "alert_manager.h"
#include "ws_broadcast.h"

using json = nlohmann::json;
using namespace std::chrono_literals;

static constexpr int NUM_PUMPS = 4;
static constexpr int DEFAULT_UDP_PORT = 5000;
static constexpr int DEFAULT_HTTP_PORT = 8080;
static constexpr const char* DEFAULT_CH_HOST = "localhost";
static constexpr int DEFAULT_CH_PORT = 9000;
static constexpr const char* DEFAULT_CH_DB = "pump_monitor";
static constexpr const char* DEFAULT_MQTT_BROKER = "tcp://localhost:1883";
static constexpr int DEFAULT_DIAGNOSIS_INTERVAL_MS = 5000;
static constexpr int DEFAULT_PREDICTION_INTERVAL_MS = 30000;
static constexpr int DEFAULT_WS_BROADCAST_INTERVAL_MS = 200;

struct AppConfig {
    int udp_port = DEFAULT_UDP_PORT;
    int http_port = DEFAULT_HTTP_PORT;
    std::string ch_host = DEFAULT_CH_HOST;
    int ch_port = DEFAULT_CH_PORT;
    std::string ch_db = DEFAULT_CH_DB;
    std::string ch_user;
    std::string ch_password;
    std::string mqtt_broker = DEFAULT_MQTT_BROKER;
    int diagnosis_interval_ms = DEFAULT_DIAGNOSIS_INTERVAL_MS;
    int prediction_interval_ms = DEFAULT_PREDICTION_INTERVAL_MS;
};

static std::string env_or(const char* name, const std::string& fallback) {
    const char* val = std::getenv(name);
    return val ? std::string(val) : fallback;
}

static int env_or_int(const char* name, int fallback) {
    const char* val = std::getenv(name);
    return val ? std::atoi(val) : fallback;
}

static AppConfig parse_args(int argc, char** argv) {
    AppConfig cfg;
    cfg.udp_port = env_or_int("PUMP_UDP_PORT", DEFAULT_UDP_PORT);
    cfg.http_port = env_or_int("PUMP_HTTP_PORT", DEFAULT_HTTP_PORT);
    cfg.ch_host = env_or("PUMP_CH_HOST", DEFAULT_CH_HOST);
    cfg.ch_port = env_or_int("PUMP_CH_PORT", DEFAULT_CH_PORT);
    cfg.ch_db = env_or("PUMP_CH_DB", DEFAULT_CH_DB);
    cfg.ch_user = env_or("PUMP_CH_USER", "");
    cfg.ch_password = env_or("PUMP_CH_PASSWORD", "");
    cfg.mqtt_broker = env_or("PUMP_MQTT_BROKER", DEFAULT_MQTT_BROKER);

    for (int i = 1; i < argc; ++i) {
        std::string arg(argv[i]);
        if ((arg == "--udp-port" || arg == "-u") && i + 1 < argc) {
            cfg.udp_port = std::atoi(argv[++i]);
        } else if ((arg == "--http-port" || arg == "-p") && i + 1 < argc) {
            cfg.http_port = std::atoi(argv[++i]);
        } else if ((arg == "--ch-host") && i + 1 < argc) {
            cfg.ch_host = argv[++i];
        } else if ((arg == "--ch-port") && i + 1 < argc) {
            cfg.ch_port = std::atoi(argv[++i]);
        } else if ((arg == "--ch-db") && i + 1 < argc) {
            cfg.ch_db = argv[++i];
        } else if ((arg == "--ch-user") && i + 1 < argc) {
            cfg.ch_user = argv[++i];
        } else if ((arg == "--ch-password") && i + 1 < argc) {
            cfg.ch_password = argv[++i];
        } else if ((arg == "--mqtt-broker" || arg == "-m") && i + 1 < argc) {
            cfg.mqtt_broker = argv[++i];
        } else if ((arg == "--diagnosis-interval") && i + 1 < argc) {
            cfg.diagnosis_interval_ms = std::atoi(argv[++i]);
        } else if ((arg == "--prediction-interval") && i + 1 < argc) {
            cfg.prediction_interval_ms = std::atoi(argv[++i]);
        } else if (arg == "--help" || arg == "-h") {
            std::printf(
                "Nuclear Pump Monitoring Server\n"
                "Usage: pump_server [OPTIONS]\n\n"
                "Options:\n"
                "  -u, --udp-port PORT         UDP receive port (default: %d, env: PUMP_UDP_PORT)\n"
                "  -p, --http-port PORT        HTTP/WebSocket port (default: %d, env: PUMP_HTTP_PORT)\n"
                "      --ch-host HOST          ClickHouse host (default: %s, env: PUMP_CH_HOST)\n"
                "      --ch-port PORT          ClickHouse port (default: %d, env: PUMP_CH_PORT)\n"
                "      --ch-db DB              ClickHouse database (default: %s, env: PUMP_CH_DB)\n"
                "      --ch-user USER          ClickHouse user (env: PUMP_CH_USER)\n"
                "      --ch-password PASS      ClickHouse password (env: PUMP_CH_PASSWORD)\n"
                "  -m, --mqtt-broker URL       MQTT broker URL (default: %s, env: PUMP_MQTT_BROKER)\n"
                "      --diagnosis-interval MS Diagnosis interval ms (default: %d)\n"
                "      --prediction-interval MS Prediction interval ms (default: %d)\n"
                "  -h, --help                  Show this help\n",
                DEFAULT_UDP_PORT, DEFAULT_HTTP_PORT, DEFAULT_CH_HOST,
                DEFAULT_CH_PORT, DEFAULT_CH_DB, DEFAULT_MQTT_BROKER,
                DEFAULT_DIAGNOSIS_INTERVAL_MS, DEFAULT_PREDICTION_INTERVAL_MS
            );
            std::exit(0);
        }
    }
    return cfg;
}

struct SensorReading {
    uint8_t pump_id;
    uint16_t sensor_id;
    uint8_t sensor_type;
    std::string location;
    float value;
    int64_t timestamp_ms;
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

class ThreadSafeQueue {
public:
    void push(SensorReading reading) {
        std::lock_guard<std::mutex> lock(mutex_);
        queue_.push(std::move(reading));
        cv_.notify_one();
    }

    bool pop(SensorReading& reading, int timeout_ms = 100) {
        std::unique_lock<std::mutex> lock(mutex_);
        if (!cv_.wait_for(lock, std::chrono::milliseconds(timeout_ms),
                          [this] { return !queue_.empty() || shutdown_; })) {
            return false;
        }
        if (shutdown_ && queue_.empty()) return false;
        if (queue_.empty()) return false;
        reading = std::move(queue_.front());
        queue_.pop();
        return true;
    }

    void shutdown() {
        std::lock_guard<std::mutex> lock(mutex_);
        shutdown_ = true;
        cv_.notify_all();
    }

    size_t size() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return queue_.size();
    }

private:
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    std::queue<SensorReading> queue_;
    bool shutdown_ = false;
};

struct LatestReading {
    SensorReading reading;
    std::chrono::steady_clock::time_point received_at;
};

class SharedState {
public:
    void update_reading(const SensorReading& r) {
        std::lock_guard<std::mutex> lock(mutex_);
        latest_[r.pump_id][r.sensor_id] = {r, std::chrono::steady_clock::now()};
    }

    std::map<uint16_t, LatestReading> get_latest(uint8_t pump_id) const {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = latest_.find(pump_id);
        if (it == latest_.end()) return {};
        return it->second;
    }

    void update_pump_status(uint8_t pump_id, const PumpStatus& status) {
        std::lock_guard<std::mutex> lock(mutex_);
        pump_statuses_[pump_id] = status;
    }

    PumpStatus get_pump_status(uint8_t pump_id) const {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = pump_statuses_.find(pump_id);
        if (it == pump_statuses_.end()) return {pump_id, "", "unknown", 0.0f, "", "", 0.0f, 0};
        return it->second;
    }

    std::vector<PumpStatus> get_all_pump_statuses() const {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<PumpStatus> result;
        for (int i = 1; i <= NUM_PUMPS; ++i) {
            auto it = pump_statuses_.find(i);
            if (it != pump_statuses_.end()) {
                result.push_back(it->second);
            } else {
                PumpStatus ps{};
                ps.pump_id = static_cast<uint8_t>(i);
                ps.name = "PUMP-" + std::to_string(i);
                ps.status = "unknown";
                ps.health_index = 0.0f;
                ps.rul_days = 0.0f;
                result.push_back(ps);
            }
        }
        return result;
    }

    void add_ws_broadcast_message(const std::string& topic, const json& payload) {
        std::lock_guard<std::mutex> lock(ws_mutex_);
        ws_queue_.push(json{{"topic", topic}, {"data", payload}, {"ts", std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count()}});
        ws_cv_.notify_one();
    }

    bool pop_ws_message(json& msg, int timeout_ms = 50) {
        std::unique_lock<std::mutex> lock(ws_mutex_);
        if (!ws_cv_.wait_for(lock, std::chrono::milliseconds(timeout_ms),
                             [this] { return !ws_queue_.empty() || ws_shutdown_; })) {
            return false;
        }
        if (ws_shutdown_ && ws_queue_.empty()) return false;
        if (ws_queue_.empty()) return false;
        msg = std::move(ws_queue_.front());
        ws_queue_.pop();
        return true;
    }

    void shutdown_ws() {
        std::lock_guard<std::mutex> lock(ws_mutex_);
        ws_shutdown_ = true;
        ws_cv_.notify_all();
    }

private:
    mutable std::mutex mutex_;
    std::map<uint8_t, std::map<uint16_t, LatestReading>> latest_;
    std::map<uint8_t, PumpStatus> pump_statuses_;

    mutable std::mutex ws_mutex_;
    std::condition_variable ws_cv_;
    std::queue<json> ws_queue_;
    bool ws_shutdown_ = false;
};

static std::string sensor_type_name(uint8_t type) {
    switch (type) {
        case 1: return "vibration";
        case 2: return "temperature";
        case 3: return "displacement";
        case 4: return "speed";
        case 5: return "current";
        default: return "unknown";
    }
}

static std::string severity_name(uint8_t sev) {
    switch (sev) {
        case 0: return "none";
        case 1: return "minor";
        case 2: return "moderate";
        case 3: return "severe";
        case 4: return "critical";
        default: return "unknown";
    }
}

static std::string fault_type_name(uint8_t ft) {
    switch (ft) {
        case 0: return "normal";
        case 1: return "inner_race";
        case 2: return "outer_race";
        case 3: return "rolling_element";
        case 4: return "seal_failure";
        default: return "unknown";
    }
}

static std::vector<json> build_sensor_list(uint8_t pump_id) {
    static const struct {
        std::string group;
        std::vector<std::pair<std::string, std::vector<int>>> types;
    } sensor_groups[] = {
        {"bearing_de", {
            {"vibration", {1,2,3,4,5,6}},
            {"temperature", {1,2,3}},
            {"displacement", {1,2}},
        }},
        {"bearing_nde", {
            {"vibration", {7,8,9,10,11,12}},
            {"temperature", {4,5,6}},
            {"displacement", {3,4}},
        }},
        {"seal", {
            {"vibration", {13,14,15,16}},
            {"temperature", {7,8}},
            {"displacement", {5,6}},
        }},
        {"motor", {
            {"vibration", {17,18,19,20,21,22}},
            {"temperature", {9,10,11,12,13}},
            {"current", {1,2,3,4,5,6,7,8}},
        }},
        {"flywheel", {
            {"vibration", {23,24,25,26}},
            {"temperature", {14,15}},
            {"displacement", {7,8}},
        }},
        {"shaft_impeller", {
            {"vibration", {27,28,29,30}},
            {"temperature", {16}},
            {"speed", {1,2,3,4}},
        }},
    };

    static const std::map<std::string, int> type_offsets = {
        {"vibration", 0}, {"temperature", 24}, {"displacement", 40},
        {"speed", 48}, {"current", 52},
    };

    std::vector<json> sensors;
    int base = (pump_id - 1) * 60;

    for (const auto& group : sensor_groups) {
        for (const auto& [type_name, ids] : group.types) {
            int offset = type_offsets.at(type_name);
            for (int local_id : ids) {
                int global_id = base + offset + local_id;
                sensors.push_back(json{
                    {"sensor_id", global_id},
                    {"sensor_type", type_name},
                    {"location", group.group},
                    {"pump_id", pump_id},
                });
            }
        }
    }
    return sensors;
}

static std::atomic<bool> g_running{true};

static void signal_handler(int signum) {
    g_running.store(false);
}

struct PerSocketData {
    uint64_t conn_id;
};

static uint64_t next_conn_id() {
    static std::atomic<uint64_t> counter{0};
    return counter.fetch_add(1);
}

int main(int argc, char** argv) {
    std::signal(SIGINT, signal_handler);
    std::signal(SIGTERM, signal_handler);

    AppConfig config = parse_args(argc, argv);

    std::printf("[MAIN] Nuclear Pump Monitoring Server starting\n");
    std::printf("[MAIN] UDP port: %d, HTTP port: %d\n", config.udp_port, config.http_port);
    std::printf("[MAIN] ClickHouse: %s:%d/%s\n", config.ch_host.c_str(), config.ch_port, config.ch_db.c_str());
    std::printf("[MAIN] MQTT broker: %s\n", config.mqtt_broker.c_str());

    auto shared_state = std::make_shared<SharedState>();
    auto sensor_queue = std::make_shared<ThreadSafeQueue>();
    auto diag_queue = std::make_shared<ThreadSafeQueue>();

    for (int i = 1; i <= NUM_PUMPS; ++i) {
        PumpStatus ps{};
        ps.pump_id = static_cast<uint8_t>(i);
        ps.name = "PUMP-" + std::to_string(i);
        ps.status = "normal";
        ps.health_index = 1.0f;
        ps.fault_type = "normal";
        ps.severity = "none";
        ps.rul_days = 365.0f;
        ps.last_update_ms = 0;
        shared_state->update_pump_status(static_cast<uint8_t>(i), ps);
    }

    UdpReceiver udp_receiver(config.udp_port);

    ClickHouseWriter ch_writer(config.ch_host, config.ch_port, config.ch_db,
                               config.ch_user, config.ch_password);

    FaultDiagnosis fault_diagnosis;
    DegradationPredictor degradation_predictor;
    AlertManager alert_manager(config.mqtt_broker);

    WsBroadcast ws_broadcast;

    std::thread udp_thread([&]() {
        std::printf("[UDP] Receiver thread started on port %d\n", config.udp_port);
        udp_receiver.start([&](const uint8_t* data, size_t len, const std::string& from) {
            if (len < 8) return;

            uint16_t magic = (static_cast<uint16_t>(data[0]) << 8) | data[1];
            if (magic != 0xECA7) return;

            uint16_t frame_count = (static_cast<uint16_t>(data[2]) << 8) | data[3];
            const uint8_t* json_start = data + 8;
            size_t json_len = len - 8;

            try {
                auto j = json::parse(json_start, json_start + json_len);
                if (!j.contains("readings") || !j["readings"].is_array()) return;

                for (const auto& r : j["readings"]) {
                    SensorReading reading;
                    reading.pump_id = r.value("pump_id", (uint8_t)0);
                    reading.sensor_id = r.value("sensor_id", (uint16_t)0);
                    reading.sensor_type = r.value("sensor_type", (uint8_t)0);
                    reading.location = r.value("location", std::string(""));
                    reading.value = r.value("value", 0.0f);
                    reading.timestamp_ms = r.value("timestamp", (int64_t)0);

                    shared_state->update_reading(reading);
                    sensor_queue->push(reading);
                    diag_queue->push(reading);
                }
            } catch (const json::parse_error&) {
                return;
            }
        });
        std::printf("[UDP] Receiver thread stopped\n");
    });

    std::thread ch_thread([&]() {
        std::printf("[CH] Writer thread started\n");
        std::vector<SensorReading> batch;
        batch.reserve(256);

        while (g_running.load()) {
            batch.clear();
            SensorReading reading;
            auto deadline = std::chrono::steady_clock::now() + 100ms;
            while (sensor_queue->pop(reading, 10)) {
                batch.push_back(std::move(reading));
                if (batch.size() >= 256) break;
                if (std::chrono::steady_clock::now() >= deadline) break;
            }
            if (!batch.empty()) {
                try {
                    ch_writer.write_batch(batch);
                } catch (const std::exception& e) {
                    std::fprintf(stderr, "[CH] Write error: %s\n", e.what());
                }
            }
        }

        SensorReading remaining;
        while (sensor_queue->pop(remaining, 0)) {
            batch.push_back(std::move(remaining));
        }
        if (!batch.empty()) {
            try {
                ch_writer.write_batch(batch);
            } catch (const std::exception& e) {
                std::fprintf(stderr, "[CH] Final write error: %s\n", e.what());
            }
        }
        std::printf("[CH] Writer thread stopped\n");
    });

    std::thread diagnosis_thread([&]() {
        std::printf("[DIAG] Diagnosis thread started (interval: %dms)\n", config.diagnosis_interval_ms);
        std::map<uint8_t, std::vector<SensorReading>> pump_buffers;

        while (g_running.load()) {
            SensorReading reading;
            if (diag_queue->pop(reading, config.diagnosis_interval_ms)) {
                pump_buffers[reading.pump_id].push_back(std::move(reading));
            }

            auto now = std::chrono::steady_clock::now();
            for (auto& [pump_id, readings] : pump_buffers) {
                if (readings.size() >= 30) {
                    try {
                        auto result = fault_diagnosis.diagnose(pump_id, readings);

                        json diag_json = {
                            {"pump_id", pump_id},
                            {"fault_type", fault_type_name(result.fault_type)},
                            {"confidence", result.confidence},
                            {"severity", severity_name(result.severity)},
                            {"affected_sensors", result.affected_sensors},
                            {"details", result.details},
                        };

                        PumpStatus ps = shared_state->get_pump_status(pump_id);
                        ps.fault_type = fault_type_name(result.fault_type);
                        ps.severity = severity_name(result.severity);
                        if (result.severity >= 3) {
                            ps.status = "critical";
                        } else if (result.severity >= 2) {
                            ps.status = "warning";
                        } else if (result.fault_type == 0) {
                            ps.status = "normal";
                        } else {
                            ps.status = "degraded";
                        }
                        ps.last_update_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::system_clock::now().time_since_epoch()).count();
                        shared_state->update_pump_status(pump_id, ps);

                        shared_state->add_ws_broadcast_message("diagnosis", diag_json);

                        if (result.severity >= 2) {
                            try {
                                alert_manager.create_alert(
                                    pump_id,
                                    result.severity >= 3 ? 2 : 1,
                                    "Fault detected: " + fault_type_name(result.fault_type) +
                                    " (severity: " + severity_name(result.severity) +
                                    ", confidence: " + std::to_string(result.confidence) + ")",
                                    result.fault_type
                                );
                            } catch (const std::exception& e) {
                                std::fprintf(stderr, "[DIAG] Alert creation error: %s\n", e.what());
                            }
                        }
                    } catch (const std::exception& e) {
                        std::fprintf(stderr, "[DIAG] Diagnosis error: %s\n", e.what());
                    }
                    readings.clear();
                }
            }
        }
        std::printf("[DIAG] Diagnosis thread stopped\n");
    });

    std::thread prediction_thread([&]() {
        std::printf("[PRED] Prediction thread started (interval: %dms)\n", config.prediction_interval_ms);
        std::map<uint8_t, std::vector<SensorReading>> pred_buffers;

        while (g_running.load()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(config.prediction_interval_ms));
            if (!g_running.load()) break;

            for (int i = 1; i <= NUM_PUMPS; ++i) {
                auto latest = shared_state->get_latest(static_cast<uint8_t>(i));
                std::vector<SensorReading> readings;
                readings.reserve(latest.size());
                for (const auto& [sid, lr] : latest) {
                    readings.push_back(lr.reading);
                }

                if (readings.empty()) continue;

                try {
                    auto pred = degradation_predictor.predict(static_cast<uint8_t>(i), readings);

                    json pred_json = {
                        {"pump_id", i},
                        {"rul_days", pred.rul_days},
                        {"health_index", pred.health_index},
                        {"temp_change_rate", pred.temp_change_rate},
                        {"vibration_trend", pred.vibration_trend},
                        {"confidence", pred.confidence},
                    };

                    PumpStatus ps = shared_state->get_pump_status(static_cast<uint8_t>(i));
                    ps.health_index = pred.health_index;
                    ps.rul_days = pred.rul_days;
                    ps.last_update_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::system_clock::now().time_since_epoch()).count();
                    shared_state->update_pump_status(static_cast<uint8_t>(i), ps);

                    shared_state->add_ws_broadcast_message("prediction", pred_json);

                    if (pred.rul_days < 30.0f) {
                        try {
                            alert_manager.create_alert(
                                static_cast<uint8_t>(i), 2,
                                "Low RUL: " + std::to_string(pred.rul_days) + " days remaining",
                                0
                            );
                        } catch (const std::exception& e) {
                            std::fprintf(stderr, "[PRED] Alert creation error: %s\n", e.what());
                        }
                    }
                } catch (const std::exception& e) {
                    std::fprintf(stderr, "[PRED] Prediction error for pump %d: %s\n", i, e.what());
                }
            }
        }
        std::printf("[PRED] Prediction thread stopped\n");
    });

    std::thread alert_thread([&]() {
        std::printf("[ALERT] Alert manager thread started\n");
        try {
            alert_manager.start();
        } catch (const std::exception& e) {
            std::fprintf(stderr, "[ALERT] MQTT connection error: %s\n", e.what());
        }

        while (g_running.load()) {
            try {
                auto alerts = alert_manager.check_pending_alerts();
                for (const auto& alert : alerts) {
                    json alert_json = {
                        {"alert_id", alert.alert_id},
                        {"pump_id", alert.pump_id},
                        {"alert_level", alert.alert_level},
                        {"message", alert.message},
                        {"fault_type", fault_type_name(alert.fault_type)},
                    };
                    shared_state->add_ws_broadcast_message("alert", alert_json);
                }
            } catch (const std::exception& e) {
                std::fprintf(stderr, "[ALERT] Check error: %s\n", e.what());
            }
            std::this_thread::sleep_for(1s);
        }

        alert_manager.stop();
        std::printf("[ALERT] Alert manager thread stopped\n");
    });

    uWS::App app;

    app.get("/api/pumps", [&shared_state, &ch_writer](auto* res, auto* req) {
        try {
            auto statuses = shared_state->get_all_pump_statuses();
            json pumps = json::array();
            for (const auto& ps : statuses) {
                pumps.push_back(json{
                    {"pump_id", ps.pump_id},
                    {"name", ps.name},
                    {"status", ps.status},
                    {"health_index", ps.health_index},
                    {"fault_type", ps.fault_type},
                    {"severity", ps.severity},
                    {"rul_days", ps.rul_days},
                    {"last_update_ms", ps.last_update_ms},
                });
            }
            res->writeHeader("Content-Type", "application/json")
               ->writeHeader("Access-Control-Allow-Origin", "*")
               ->end(pumps.dump());
        } catch (const std::exception& e) {
            json err = {{"error", e.what()}};
            res->writeStatus("500 Internal Server Error")
               ->writeHeader("Content-Type", "application/json")
               ->end(err.dump());
        }
    });

    app.get("/api/pump/:id/sensors", [](auto* res, auto* req) {
        try {
            std::string id_str(req->getParameter("id"));
            int pump_id = std::stoi(id_str);
            if (pump_id < 1 || pump_id > NUM_PUMPS) {
                json err = {{"error", "Invalid pump id. Must be 1-4."}};
                res->writeStatus("404 Not Found")
                   ->writeHeader("Content-Type", "application/json")
                   ->end(err.dump());
                return;
            }
            auto sensors = build_sensor_list(static_cast<uint8_t>(pump_id));
            res->writeHeader("Content-Type", "application/json")
               ->writeHeader("Access-Control-Allow-Origin", "*")
               ->end(json(sensors).dump());
        } catch (const std::exception& e) {
            json err = {{"error", e.what()}};
            res->writeStatus("500 Internal Server Error")
               ->writeHeader("Content-Type", "application/json")
               ->end(err.dump());
        }
    });

    app.get("/api/pump/:id/data", [&ch_writer](auto* res, auto* req) {
        try {
            std::string id_str(req->getParameter("id"));
            int pump_id = std::stoi(id_str);
            if (pump_id < 1 || pump_id > NUM_PUMPS) {
                json err = {{"error", "Invalid pump id. Must be 1-4."}};
                res->writeStatus("404 Not Found")
                   ->writeHeader("Content-Type", "application/json")
                   ->end(err.dump());
                return;
            }

            std::string sensor_id_str;
            std::string from_str;
            std::string to_str;

            auto query = req->getQuery();
            std::string qstr(query.data(), query.length());
            std::istringstream qss(qstr);
            std::string pair;
            while (std::getline(qss, pair, '&')) {
                auto eq = pair.find('=');
                if (eq == std::string::npos) continue;
                std::string key = pair.substr(0, eq);
                std::string val = pair.substr(eq + 1);
                if (key == "sensor_id") sensor_id_str = val;
                else if (key == "from") from_str = val;
                else if (key == "to") to_str = val;
            }

            int sensor_id = sensor_id_str.empty() ? -1 : std::stoi(sensor_id_str);
            int64_t from_ts = from_str.empty() ? 0 : std::stoll(from_str);
            int64_t to_ts = to_str.empty() ? std::numeric_limits<int64_t>::max() : std::stoll(to_str);

            auto rows = ch_writer.query_sensor_data(
                static_cast<uint8_t>(pump_id),
                sensor_id >= 0 ? std::optional<uint16_t>(static_cast<uint16_t>(sensor_id)) : std::nullopt,
                from_ts, to_ts
            );

            json result = json::array();
            for (const auto& row : rows) {
                result.push_back(json{
                    {"pump_id", row.pump_id},
                    {"sensor_id", row.sensor_id},
                    {"sensor_type", sensor_type_name(row.sensor_type)},
                    {"location", row.location},
                    {"value", row.value},
                    {"timestamp", row.timestamp_ms},
                });
            }
            res->writeHeader("Content-Type", "application/json")
               ->writeHeader("Access-Control-Allow-Origin", "*")
               ->end(result.dump());
        } catch (const std::exception& e) {
            json err = {{"error", e.what()}};
            res->writeStatus("500 Internal Server Error")
               ->writeHeader("Content-Type", "application/json")
               ->end(err.dump());
        }
    });

    app.get("/api/pump/:id/spectrum", [&ch_writer](auto* res, auto* req) {
        try {
            std::string id_str(req->getParameter("id"));
            int pump_id = std::stoi(id_str);
            if (pump_id < 1 || pump_id > NUM_PUMPS) {
                json err = {{"error", "Invalid pump id. Must be 1-4."}};
                res->writeStatus("404 Not Found")
                   ->writeHeader("Content-Type", "application/json")
                   ->end(err.dump());
                return;
            }

            std::string sensor_id_str;
            auto query = req->getQuery();
            std::string qstr(query.data(), query.length());
            auto eq = qstr.find("sensor_id=");
            if (eq != std::string::npos) {
                auto amp = qstr.find('&', eq);
                sensor_id_str = qstr.substr(eq + 10, amp == std::string::npos ? std::string::npos : amp - eq - 10);
            }

            if (sensor_id_str.empty()) {
                json err = {{"error", "sensor_id query parameter is required"}};
                res->writeStatus("400 Bad Request")
                   ->writeHeader("Content-Type", "application/json")
                   ->end(err.dump());
                return;
            }

            uint16_t sensor_id = static_cast<uint16_t>(std::stoi(sensor_id_str));

            auto spectrum = ch_writer.query_spectrum(
                static_cast<uint8_t>(pump_id), sensor_id
            );

            json result = {
                {"pump_id", pump_id},
                {"sensor_id", sensor_id},
                {"fft_data", spectrum.fft_data},
                {"envelope_data", spectrum.envelope_data},
                {"order_data", spectrum.order_data},
                {"dominant_freq", spectrum.dominant_freq},
                {"rms_value", spectrum.rms_value},
                {"peak_value", spectrum.peak_value},
                {"crest_factor", spectrum.crest_factor},
                {"kurtosis", spectrum.kurtosis},
                {"timestamp", spectrum.timestamp_ms},
            };
            res->writeHeader("Content-Type", "application/json")
               ->writeHeader("Access-Control-Allow-Origin", "*")
               ->end(result.dump());
        } catch (const std::exception& e) {
            json err = {{"error", e.what()}};
            res->writeStatus("500 Internal Server Error")
               ->writeHeader("Content-Type", "application/json")
               ->end(err.dump());
        }
    });

    app.get("/api/pump/:id/diagnosis", [&ch_writer](auto* res, auto* req) {
        try {
            std::string id_str(req->getParameter("id"));
            int pump_id = std::stoi(id_str);
            if (pump_id < 1 || pump_id > NUM_PUMPS) {
                json err = {{"error", "Invalid pump id. Must be 1-4."}};
                res->writeStatus("404 Not Found")
                   ->writeHeader("Content-Type", "application/json")
                   ->end(err.dump());
                return;
            }

            auto diag = ch_writer.query_latest_diagnosis(static_cast<uint8_t>(pump_id));

            json result = {
                {"pump_id", pump_id},
                {"diagnosis_time", diag.diagnosis_time_ms},
                {"fault_type", fault_type_name(diag.fault_type)},
                {"confidence", diag.confidence},
                {"severity", severity_name(diag.severity)},
                {"affected_sensors", diag.affected_sensors},
                {"details", diag.details},
                {"model_version", diag.model_version},
            };
            res->writeHeader("Content-Type", "application/json")
               ->writeHeader("Access-Control-Allow-Origin", "*")
               ->end(result.dump());
        } catch (const std::exception& e) {
            json err = {{"error", e.what()}};
            res->writeStatus("500 Internal Server Error")
               ->writeHeader("Content-Type", "application/json")
               ->end(err.dump());
        }
    });

    app.get("/api/pump/:id/prediction", [&ch_writer](auto* res, auto* req) {
        try {
            std::string id_str(req->getParameter("id"));
            int pump_id = std::stoi(id_str);
            if (pump_id < 1 || pump_id > NUM_PUMPS) {
                json err = {{"error", "Invalid pump id. Must be 1-4."}};
                res->writeStatus("404 Not Found")
                   ->writeHeader("Content-Type", "application/json")
                   ->end(err.dump());
                return;
            }

            auto pred = ch_writer.query_latest_prediction(static_cast<uint8_t>(pump_id));

            json result = {
                {"pump_id", pump_id},
                {"prediction_time", pred.prediction_time_ms},
                {"rul_days", pred.rul_days},
                {"health_index", pred.health_index},
                {"temp_change_rate", pred.temp_change_rate},
                {"vibration_trend", pred.vibration_trend},
                {"confidence", pred.confidence},
                {"model_version", pred.model_version},
            };
            res->writeHeader("Content-Type", "application/json")
               ->writeHeader("Access-Control-Allow-Origin", "*")
               ->end(result.dump());
        } catch (const std::exception& e) {
            json err = {{"error", e.what()}};
            res->writeStatus("500 Internal Server Error")
               ->writeHeader("Content-Type", "application/json")
               ->end(err.dump());
        }
    });

    app.get("/api/alerts", [&ch_writer](auto* res, auto* req) {
        try {
            auto alerts = ch_writer.query_active_alerts();
            json result = json::array();
            for (const auto& a : alerts) {
                result.push_back(json{
                    {"alert_id", a.alert_id},
                    {"pump_id", a.pump_id},
                    {"alert_time", a.alert_time_ms},
                    {"alert_level", a.alert_level},
                    {"message", a.message},
                    {"fault_type", fault_type_name(a.fault_type)},
                    {"acknowledged", a.acknowledged},
                    {"power_reduced", a.power_reduced},
                });
            }
            res->writeHeader("Content-Type", "application/json")
               ->writeHeader("Access-Control-Allow-Origin", "*")
               ->end(result.dump());
        } catch (const std::exception& e) {
            json err = {{"error", e.what()}};
            res->writeStatus("500 Internal Server Error")
               ->writeHeader("Content-Type", "application/json")
               ->end(err.dump());
        }
    });

    app.post("/api/alerts/:id/acknowledge", [&ch_writer, &alert_manager](auto* res, auto* req) {
        try {
            std::string alert_id(req->getParameter("id"));
            if (alert_id.empty()) {
                json err = {{"error", "Alert ID is required"}};
                res->writeStatus("400 Bad Request")
                   ->writeHeader("Content-Type", "application/json")
                   ->end(err.dump());
                return;
            }

            ch_writer.acknowledge_alert(alert_id);
            alert_manager.acknowledge_alert(alert_id);

            json result = {{"alert_id", alert_id}, {"acknowledged", true}};
            res->writeHeader("Content-Type", "application/json")
               ->writeHeader("Access-Control-Allow-Origin", "*")
               ->end(result.dump());
        } catch (const std::exception& e) {
            json err = {{"error", e.what()}};
            res->writeStatus("500 Internal Server Error")
               ->writeHeader("Content-Type", "application/json")
               ->end(err.dump());
        }
    });

    app.get("/api/maintenance", [&ch_writer](auto* res, auto* req) {
        try {
            auto orders = ch_writer.query_maintenance_orders();
            json result = json::array();
            for (const auto& o : orders) {
                result.push_back(json{
                    {"order_id", o.order_id},
                    {"pump_id", o.pump_id},
                    {"created_time", o.created_time_ms},
                    {"rul_days", o.rul_days},
                    {"fault_type", fault_type_name(o.fault_type)},
                    {"description", o.description},
                    {"status", o.status},
                    {"priority", o.priority},
                });
            }
            res->writeHeader("Content-Type", "application/json")
               ->writeHeader("Access-Control-Allow-Origin", "*")
               ->end(result.dump());
        } catch (const std::exception& e) {
            json err = {{"error", e.what()}};
            res->writeStatus("500 Internal Server Error")
               ->writeHeader("Content-Type", "application/json")
               ->end(err.dump());
        }
    });

    std::mutex ws_connections_mutex;
    std::map<uint64_t, uWS::WebSocket<false, true, PerSocketData>*> ws_connections;

    app.ws<PerSocketData>("/ws", [&ws_connections, &ws_connections_mutex, &shared_state](
        auto* ws, auto&& args) {

        ws->subscribe("sensor_data");
        ws->subscribe("diagnosis");
        ws->subscribe("prediction");
        ws->subscribe("alert");

    }).onOpen([&ws_connections, &ws_connections_mutex](auto* ws) {
        auto conn_id = next_conn_id();
        ws->getUserData()->conn_id = conn_id;
        {
            std::lock_guard<std::mutex> lock(ws_connections_mutex);
            ws_connections[conn_id] = ws;
        }
        std::printf("[WS] Client connected: %llu\n", (unsigned long long)conn_id);

        json hello = {
            {"topic", "connected"},
            {"data", {{"conn_id", conn_id}, {"message", "Nuclear Pump Monitor WebSocket"}}},
        };
        ws->send(hello.dump(), uWS::OpCode::TEXT);

    }).onMessage([&shared_state](auto* ws, std::string_view message, uWS::OpCode opCode) {
        try {
            auto msg = json::parse(message);
            if (msg.contains("action")) {
                std::string action = msg["action"];
                if (action == "subscribe" && msg.contains("topics")) {
                    for (const auto& topic : msg["topics"]) {
                        ws->subscribe(topic.get<std::string>());
                    }
                } else if (action == "unsubscribe" && msg.contains("topics")) {
                    for (const auto& topic : msg["topics"]) {
                        ws->unsubscribe(topic.get<std::string>());
                    }
                } else if (action == "ping") {
                    json pong = {{"topic", "pong"}, {"data", nullptr}};
                    ws->send(pong.dump(), uWS::OpCode::TEXT);
                }
            }
        } catch (const json::parse_error&) {}
    }).onClose([&ws_connections, &ws_connections_mutex](auto* ws, int code, std::string_view message) {
        auto conn_id = ws->getUserData()->conn_id;
        {
            std::lock_guard<std::mutex> lock(ws_connections_mutex);
            ws_connections.erase(conn_id);
        }
        std::printf("[WS] Client disconnected: %llu (code: %d)\n", (unsigned long long)conn_id, code);
    }).onUpgrade([](auto* res, auto* req, auto* context) {
        res->template upgrade<PerSocketData>(
            {}, req->getHeader("sec-websocket-key"),
            req->getHeader("sec-websocket-protocol"),
            req->getHeader("sec-websocket-extensions"),
            context
        );
    });

    app.any("/*", [](auto* res, auto* req) {
        res->writeStatus("404 Not Found")
           ->writeHeader("Content-Type", "application/json")
           ->end(json{{"error", "Not found"}}.dump());
    });

    std::thread ws_broadcast_thread([&]() {
        std::printf("[WS-BCAST] Broadcast thread started\n");
        json msg;
        while (g_running.load()) {
            if (shared_state->pop_ws_message(msg, DEFAULT_WS_BROADCAST_INTERVAL_MS)) {
                std::string payload = msg.dump();
                std::lock_guard<std::mutex> lock(ws_connections_mutex);
                for (auto& [conn_id, ws_ptr] : ws_connections) {
                    ws_ptr->send(payload, uWS::OpCode::TEXT);
                }
            }
        }

        json remaining;
        while (shared_state->pop_ws_message(remaining, 0)) {
            std::string payload = remaining.dump();
            std::lock_guard<std::mutex> lock(ws_connections_mutex);
            for (auto& [conn_id, ws_ptr] : ws_connections) {
                ws_ptr->send(payload, uWS::OpCode::TEXT);
            }
        }
        std::printf("[WS-BCAST] Broadcast thread stopped\n");
    });

    std::thread sensor_broadcast_thread([&]() {
        std::printf("[SENSOR-BCAST] Sensor broadcast thread started\n");
        while (g_running.load()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(DEFAULT_WS_BROADCAST_INTERVAL_MS));
            if (!g_running.load()) break;

            for (int i = 1; i <= NUM_PUMPS; ++i) {
                auto latest = shared_state->get_latest(static_cast<uint8_t>(i));
                if (latest.empty()) continue;

                json readings = json::array();
                auto now = std::chrono::steady_clock::now();
                for (const auto& [sid, lr] : latest) {
                    auto age = std::chrono::duration_cast<std::chrono::milliseconds>(now - lr.received_at).count();
                    if (age < 2000) {
                        readings.push_back(json{
                            {"pump_id", lr.reading.pump_id},
                            {"sensor_id", lr.reading.sensor_id},
                            {"sensor_type", sensor_type_name(lr.reading.sensor_type)},
                            {"location", lr.reading.location},
                            {"value", lr.reading.value},
                            {"timestamp", lr.reading.timestamp_ms},
                        });
                    }
                }
                if (!readings.empty()) {
                    shared_state->add_ws_broadcast_message("sensor_data", {
                        {"pump_id", i},
                        {"readings", readings},
                    });
                }
            }
        }
        std::printf("[SENSOR-BCAST] Sensor broadcast thread stopped\n");
    });

    std::printf("[MAIN] Starting HTTP/WebSocket server on port %d\n", config.http_port);

    app.listen(config.http_port, [&](auto* listen_socket) {
        if (listen_socket) {
            std::printf("[MAIN] Server listening on port %d\n", config.http_port);
        } else {
            std::fprintf(stderr, "[MAIN] Failed to listen on port %d\n", config.http_port);
            g_running.store(false);
        }
    }).run();

    std::printf("[MAIN] Shutting down...\n");
    g_running.store(false);

    sensor_queue->shutdown();
    diag_queue->shutdown();
    shared_state->shutdown_ws();

    udp_receiver.stop();

    udp_thread.join();
    std::printf("[MAIN] UDP thread joined\n");

    ch_thread.join();
    std::printf("[MAIN] ClickHouse thread joined\n");

    diagnosis_thread.join();
    std::printf("[MAIN] Diagnosis thread joined\n");

    prediction_thread.join();
    std::printf("[MAIN] Prediction thread joined\n");

    alert_thread.join();
    std::printf("[MAIN] Alert thread joined\n");

    ws_broadcast_thread.join();
    std::printf("[MAIN] WS broadcast thread joined\n");

    sensor_broadcast_thread.join();
    std::printf("[MAIN] Sensor broadcast thread joined\n");

    std::printf("[MAIN] Server shutdown complete\n");
    return 0;
}
