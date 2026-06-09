#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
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
#include <spdlog/spdlog.h>
#include <spdlog/sinks/stdout_color_sinks.h>
#include <prometheus/counter.h>
#include <prometheus/gauge.h>
#include <prometheus/registry.h>
#include <prometheus/exposer.h>
#include <prometheus/family.h>

#include "common.h"
#include "ethercat_driver.h"
#include "fault_diagnoser.h"
#include "lifetime_predictor.h"
#include "alarm_agent.h"
#include "clickhouse_writer.h"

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
static constexpr int DEFAULT_METRICS_PORT = 9090;
static constexpr const char* DEFAULT_CONFIG_PATH = "config/model_config.json";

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
    int metrics_port = DEFAULT_METRICS_PORT;
    std::string config_path = DEFAULT_CONFIG_PATH;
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
    cfg.config_path = env_or("PUMP_CONFIG_PATH", DEFAULT_CONFIG_PATH);
    cfg.metrics_port = env_or_int("PUMP_METRICS_PORT", DEFAULT_METRICS_PORT);

    for (int i = 1; i < argc; ++i) {
        std::string arg(argv[i]);
        if ((arg == "--udp-port" || arg == "-u") && i + 1 < argc) {
            cfg.udp_port = std::atoi(argv[++i]);
        } else if ((arg == "--http-port" || arg == "-p") && i + 1 < argc) {
            cfg.http_port = std::atoi(argv[++i]);
        } else if (arg == "--ch-host" && i + 1 < argc) {
            cfg.ch_host = argv[++i];
        } else if (arg == "--ch-port" && i + 1 < argc) {
            cfg.ch_port = std::atoi(argv[++i]);
        } else if (arg == "--ch-db" && i + 1 < argc) {
            cfg.ch_db = argv[++i];
        } else if (arg == "--ch-user" && i + 1 < argc) {
            cfg.ch_user = argv[++i];
        } else if (arg == "--ch-password" && i + 1 < argc) {
            cfg.ch_password = argv[++i];
        } else if ((arg == "--mqtt-broker" || arg == "-m") && i + 1 < argc) {
            cfg.mqtt_broker = argv[++i];
        } else if (arg == "--diagnosis-interval" && i + 1 < argc) {
            cfg.diagnosis_interval_ms = std::atoi(argv[++i]);
        } else if (arg == "--prediction-interval" && i + 1 < argc) {
            cfg.prediction_interval_ms = std::atoi(argv[++i]);
        } else if (arg == "--metrics-port" && i + 1 < argc) {
            cfg.metrics_port = std::atoi(argv[++i]);
        } else if (arg == "--config" && i + 1 < argc) {
            cfg.config_path = argv[++i];
        } else if (arg == "--help" || arg == "-h") {
            spdlog::info(
                "Nuclear Pump Monitoring Server\n"
                "Usage: pump_server [OPTIONS]\n\n"
                "Options:\n"
                "  -u, --udp-port PORT         UDP port (default: {})\n"
                "  -p, --http-port PORT        HTTP/WS port (default: {})\n"
                "      --ch-host HOST          ClickHouse host (default: {})\n"
                "      --ch-port PORT          ClickHouse port (default: {})\n"
                "      --ch-db DB              ClickHouse database (default: {})\n"
                "      --ch-user USER          ClickHouse user\n"
                "      --ch-password PASS      ClickHouse password\n"
                "  -m, --mqtt-broker URL       MQTT broker (default: {})\n"
                "      --diagnosis-interval MS Diagnosis interval (default: {})\n"
                "      --prediction-interval MS Prediction interval (default: {})\n"
                "      --metrics-port PORT     Prometheus metrics port (default: {})\n"
                "      --config PATH           Model config JSON (default: {})\n"
                "  -h, --help                  Show this help",
                DEFAULT_UDP_PORT, DEFAULT_HTTP_PORT, DEFAULT_CH_HOST,
                DEFAULT_CH_PORT, DEFAULT_CH_DB, DEFAULT_MQTT_BROKER,
                DEFAULT_DIAGNOSIS_INTERVAL_MS, DEFAULT_PREDICTION_INTERVAL_MS,
                DEFAULT_METRICS_PORT, DEFAULT_CONFIG_PATH);
            std::exit(0);
        }
    }
    return cfg;
}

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
                result.push_back(ps);
            }
        }
        return result;
    }

    void add_ws_broadcast_message(const std::string& topic, const json& payload) {
        std::lock_guard<std::mutex> lock(ws_mutex_);
        ws_queue_.push(json{{"topic", topic}, {"data", payload}, {"ts",
            std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::system_clock::now().time_since_epoch()).count()}});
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

static std::vector<json> build_sensor_list(uint8_t pump_id) {
    static const struct {
        std::string group;
        std::vector<std::pair<std::string, std::vector<int>>> types;
    } sensor_groups[] = {
        {"bearing_de", {{"vibration", {1,2,3,4,5,6}}, {"temperature", {1,2,3}}, {"displacement", {1,2}}}},
        {"bearing_nde", {{"vibration", {7,8,9,10,11,12}}, {"temperature", {4,5,6}}, {"displacement", {3,4}}}},
        {"seal", {{"vibration", {13,14,15,16}}, {"temperature", {7,8}}, {"displacement", {5,6}}}},
        {"motor", {{"vibration", {17,18,19,20,21,22}}, {"temperature", {9,10,11,12,13}}, {"current", {1,2,3,4,5,6,7,8}}}},
        {"flywheel", {{"vibration", {23,24,25,26}}, {"temperature", {14,15}}, {"displacement", {7,8}}}},
        {"shaft_impeller", {{"vibration", {27,28,29,30}}, {"temperature", {16}}, {"speed", {1,2,3,4}}}},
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
                sensors.push_back(json{{"sensor_id", global_id}, {"sensor_type", type_name},
                    {"location", group.group}, {"pump_id", pump_id}});
            }
        }
    }
    return sensors;
}

static std::atomic<bool> g_running{true};
static void signal_handler(int) { g_running.store(false); }

struct PerSocketData { uint64_t conn_id; };
static uint64_t next_conn_id() { static std::atomic<uint64_t> counter{0}; return counter.fetch_add(1); }

int main(int argc, char** argv) {
    std::signal(SIGINT, signal_handler);
    std::signal(SIGTERM, signal_handler);

    AppConfig config = parse_args(argc, argv);

    spdlog::set_level(spdlog::level::info);
    spdlog::set_pattern("[%Y-%m-%d %H:%M:%S.%e] [%n] [%^%l%$] %v");
    auto main_logger = spdlog::stdout_color_mt("main");
    spdlog::set_default_logger(main_logger);
    spdlog::stdout_color_mt("ethercat");
    spdlog::stdout_color_mt("diagnoser");
    spdlog::stdout_color_mt("predictor");
    spdlog::stdout_color_mt("alarm");
    spdlog::stdout_color_mt("clickhouse");

    spdlog::info("Nuclear Pump Monitoring Server starting");
    spdlog::info("UDP: {}, HTTP: {}, CH: {}:{}/{}, MQTT: {}, Config: {}, Metrics: {}",
        config.udp_port, config.http_port, config.ch_host, config.ch_port,
        config.ch_db, config.mqtt_broker, config.config_path, config.metrics_port);

    auto prom_registry = std::make_shared<prometheus::Registry>();
    std::string metrics_addr = "0.0.0.0:" + std::to_string(config.metrics_port);
    prometheus::Exposer prom_exposer(metrics_addr);
    prom_exposer.RegisterCollectable(prom_registry);

    auto& pump_sensor_readings_family = prometheus::BuildCounter()
        .Name("pump_sensor_readings_total")
        .Help("Total sensor readings received")
        .Register(*prom_registry);
    auto& sensor_readings_counter = pump_sensor_readings_family.Add({});

    auto& pump_diagnosis_family = prometheus::BuildCounter()
        .Name("pump_diagnosis_total")
        .Help("Total diagnoses performed")
        .Register(*prom_registry);
    std::map<std::string, prometheus::Counter*> diag_counters;
    for (int p = 1; p <= NUM_PUMPS; ++p) {
        for (int f = 0; f <= 4; ++f) {
            for (int s = 0; s <= 4; ++s) {
                std::string key = std::to_string(p) + "_" + fault_type_name(f) + "_" + severity_name(s);
                diag_counters[key] = &pump_diagnosis_family.Add({
                    {"pump_id", std::to_string(p)},
                    {"fault_type", fault_type_name(f)},
                    {"severity", severity_name(s)}
                });
            }
        }
    }

    auto& pump_prediction_rul_family = prometheus::BuildGauge()
        .Name("pump_prediction_rul_days")
        .Help("Predicted RUL in days per pump")
        .Register(*prom_registry);
    std::map<uint8_t, prometheus::Gauge*> rul_gauges;
    for (int i = 1; i <= NUM_PUMPS; ++i) {
        rul_gauges[static_cast<uint8_t>(i)] = &pump_prediction_rul_family.Add({{"pump_id", std::to_string(i)}});
    }

    auto& pump_health_index_family = prometheus::BuildGauge()
        .Name("pump_health_index")
        .Help("Health index per pump")
        .Register(*prom_registry);
    std::map<uint8_t, prometheus::Gauge*> health_gauges;
    for (int i = 1; i <= NUM_PUMPS; ++i) {
        health_gauges[static_cast<uint8_t>(i)] = &pump_health_index_family.Add({{"pump_id", std::to_string(i)}});
    }

    auto& pump_alerts_family = prometheus::BuildCounter()
        .Name("pump_alerts_total")
        .Help("Total alerts generated")
        .Register(*prom_registry);
    std::map<std::string, prometheus::Counter*> alert_counters;
    for (int p = 1; p <= NUM_PUMPS; ++p) {
        for (int l = 1; l <= 2; ++l) {
            std::string key = std::to_string(p) + "_" + std::to_string(l);
            alert_counters[key] = &pump_alerts_family.Add({
                {"pump_id", std::to_string(p)},
                {"level", std::to_string(l)}
            });
        }
    }

    auto& pump_ws_connections_family = prometheus::BuildGauge()
        .Name("pump_ws_connections")
        .Help("Current WebSocket connections")
        .Register(*prom_registry);
    auto& ws_conn_gauge = pump_ws_connections_family.Add({});

    auto& pump_ch_writes_family = prometheus::BuildCounter()
        .Name("pump_ch_writes_total")
        .Help("Total ClickHouse batch writes")
        .Register(*prom_registry);
    auto& ch_writes_counter = pump_ch_writes_family.Add({});

    auto& pump_ch_write_errors_family = prometheus::BuildCounter()
        .Name("pump_ch_write_errors_total")
        .Help("Total ClickHouse write errors")
        .Register(*prom_registry);
    auto& ch_write_errors_counter = pump_ch_write_errors_family.Add({});

    auto shared_state = std::make_shared<SharedState>();

    for (int i = 1; i <= NUM_PUMPS; ++i) {
        PumpStatus ps{};
        ps.pump_id = static_cast<uint8_t>(i);
        ps.name = "PUMP-" + std::to_string(i);
        ps.status = "normal";
        ps.health_index = 1.0f;
        ps.fault_type = "normal";
        ps.severity = "none";
        ps.rul_days = 365.0f;
        shared_state->update_pump_status(static_cast<uint8_t>(i), ps);
    }

    ClickHouseWriter ch_writer(config.ch_host, config.ch_port, config.ch_db,
                               config.ch_user, config.ch_password);

    EtherCATDriver ethercat(config.udp_port);
    FaultDiagnoser diagnoser(config.config_path);
    LifetimePredictor predictor;
    AlarmAgent alarm_agent(config.mqtt_broker);

    diagnoser.start(config.diagnosis_interval_ms,
        [&shared_state, &alarm_agent, &diag_counters](uint8_t pump_id, const DiagnosisResult& result) {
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
            if (result.severity >= 3) ps.status = "critical";
            else if (result.severity >= 2) ps.status = "warning";
            else if (result.fault_type == 0) ps.status = "normal";
            else ps.status = "degraded";
            ps.last_update_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::system_clock::now().time_since_epoch()).count();
            shared_state->update_pump_status(pump_id, ps);
            shared_state->add_ws_broadcast_message("diagnosis", diag_json);

            alarm_agent.on_diagnosis(pump_id, result);

            std::string diag_key = std::to_string(pump_id) + "_" + fault_type_name(result.fault_type) + "_" + severity_name(result.severity);
            auto diag_it = diag_counters.find(diag_key);
            if (diag_it != diag_counters.end()) {
                diag_it->second->Increment();
            }
        });

    predictor.start(config.prediction_interval_ms,
        [&shared_state, &alarm_agent, &rul_gauges, &health_gauges](uint8_t pump_id, const PredictionResult& pred, const WorkOrder& order) {
            json pred_json = {
                {"pump_id", pump_id},
                {"rul_days", pred.rul_days},
                {"health_index", pred.health_index},
                {"temp_change_rate", pred.temp_change_rate},
                {"vibration_trend", pred.vibration_trend},
                {"confidence", pred.confidence},
            };

            PumpStatus ps = shared_state->get_pump_status(pump_id);
            ps.health_index = pred.health_index;
            ps.rul_days = pred.rul_days;
            ps.last_update_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::system_clock::now().time_since_epoch()).count();
            shared_state->update_pump_status(pump_id, ps);
            shared_state->add_ws_broadcast_message("prediction", pred_json);

            alarm_agent.on_prediction(pump_id, pred, order);

            auto rul_it = rul_gauges.find(pump_id);
            if (rul_it != rul_gauges.end()) {
                rul_it->second->Set(pred.rul_days);
            }
            auto health_it = health_gauges.find(pump_id);
            if (health_it != health_gauges.end()) {
                health_it->second->Set(pred.health_index);
            }
        });

    alarm_agent.start([&shared_state, &alert_counters](const AlertEvent& evt) {
        json alert_json = {
            {"pump_id", evt.pump_id},
            {"alert_level", evt.alert_level},
            {"message", evt.message},
            {"fault_type", fault_type_name(evt.fault_type)},
        };
        shared_state->add_ws_broadcast_message("alert", alert_json);

        std::string alert_key = std::to_string(evt.pump_id) + "_" + std::to_string(evt.alert_level);
        auto alert_it = alert_counters.find(alert_key);
        if (alert_it != alert_counters.end()) {
            alert_it->second->Increment();
        }
    });

    std::mutex ch_batch_mutex;
    std::vector<SensorReading> ch_batch;
    ch_batch.reserve(512);

    std::thread ch_thread([&]() {
        spdlog::info("CH Writer thread started");
        while (g_running.load()) {
            std::vector<SensorReading> to_write;
            {
                std::lock_guard<std::mutex> lock(ch_batch_mutex);
                if (ch_batch.size() >= 256 || (!ch_batch.empty() && std::chrono::steady_clock::now().time_since_epoch().count() % 100 == 0)) {
                    to_write.swap(ch_batch);
                }
            }
            if (!to_write.empty()) {
                try {
                    ch_writer.write_batch(to_write);
                    ch_writes_counter.Increment();
                } catch (const std::exception& e) {
                    ch_write_errors_counter.Increment();
                    spdlog::error("CH Write error: {}", e.what());
                }
            }
            std::this_thread::sleep_for(100ms);
        }
        {
            std::lock_guard<std::mutex> lock(ch_batch_mutex);
            if (!ch_batch.empty()) {
                try { ch_writer.write_batch(ch_batch); ch_writes_counter.Increment(); } catch (...) { ch_write_errors_counter.Increment(); }
            }
        }
        spdlog::info("CH Writer thread stopped");
    });

    ethercat.start([&](const std::vector<SensorReading>& readings) {
        for (const auto& r : readings) {
            shared_state->update_reading(r);
            diagnoser.feed(r);
            predictor.feed(r);
            sensor_readings_counter.Increment();
        }
        {
            std::lock_guard<std::mutex> lock(ch_batch_mutex);
            ch_batch.insert(ch_batch.end(), readings.begin(), readings.end());
            if (ch_batch.size() > 512) {
                ch_batch.erase(ch_batch.begin(), ch_batch.begin() + (ch_batch.size() - 512));
            }
        }
    });

    std::thread sensor_broadcast_thread([&]() {
        spdlog::info("Sensor broadcast thread started");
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
                        {"pump_id", i}, {"readings", readings},
                    });
                }
            }
        }
        spdlog::info("Sensor broadcast thread stopped");
    });

    uWS::App app;

    app.get("/api/pumps", [&shared_state](auto* res, auto* req) {
        try {
            auto statuses = shared_state->get_all_pump_statuses();
            json pumps = json::array();
            for (const auto& ps : statuses) {
                pumps.push_back(json{
                    {"pump_id", ps.pump_id}, {"name", ps.name}, {"status", ps.status},
                    {"health_index", ps.health_index}, {"fault_type", ps.fault_type},
                    {"severity", ps.severity}, {"rul_days", ps.rul_days},
                    {"last_update_ms", ps.last_update_ms},
                });
            }
            res->writeHeader("Content-Type", "application/json")
               ->writeHeader("Access-Control-Allow-Origin", "*")->end(pumps.dump());
        } catch (const std::exception& e) {
            res->writeStatus("500")->writeHeader("Content-Type", "application/json")
               ->end(json{{"error", e.what()}}.dump());
        }
    });

    app.get("/api/pump/:id/sensors", [](auto* res, auto* req) {
        try {
            int pump_id = std::stoi(std::string(req->getParameter("id")));
            if (pump_id < 1 || pump_id > NUM_PUMPS) {
                res->writeStatus("404")->writeHeader("Content-Type", "application/json")
                   ->end(json{{"error", "Invalid pump id"}}.dump());
                return;
            }
            auto sensors = build_sensor_list(static_cast<uint8_t>(pump_id));
            res->writeHeader("Content-Type", "application/json")
               ->writeHeader("Access-Control-Allow-Origin", "*")->end(json(sensors).dump());
        } catch (const std::exception& e) {
            res->writeStatus("500")->writeHeader("Content-Type", "application/json")
               ->end(json{{"error", e.what()}}.dump());
        }
    });

    app.get("/api/pump/:id/data", [&ch_writer](auto* res, auto* req) {
        try {
            int pump_id = std::stoi(std::string(req->getParameter("id")));
            if (pump_id < 1 || pump_id > NUM_PUMPS) {
                res->writeStatus("404")->end(json{{"error", "Invalid pump id"}}.dump());
                return;
            }
            std::string sensor_id_str, from_str, to_str;
            auto query = req->getQuery();
            std::string qstr(query.data(), query.length());
            std::istringstream qss(qstr);
            std::string pair;
            while (std::getline(qss, pair, '&')) {
                auto eq = pair.find('=');
                if (eq == std::string::npos) continue;
                std::string key = pair.substr(0, eq), val = pair.substr(eq + 1);
                if (key == "sensor_id") sensor_id_str = val;
                else if (key == "from") from_str = val;
                else if (key == "to") to_str = val;
            }
            int sensor_id = sensor_id_str.empty() ? -1 : std::stoi(sensor_id_str);
            int64_t from_ts = from_str.empty() ? 0 : std::stoll(from_str);
            int64_t to_ts = to_str.empty() ? std::numeric_limits<int64_t>::max() : std::stoll(to_str);
            auto rows = ch_writer.query_sensor_data(static_cast<uint8_t>(pump_id),
                sensor_id >= 0 ? std::optional<uint16_t>(static_cast<uint16_t>(sensor_id)) : std::nullopt,
                from_ts, to_ts);
            json result = json::array();
            for (const auto& row : rows) {
                result.push_back(json{{"pump_id", row.pump_id}, {"sensor_id", row.sensor_id},
                    {"sensor_type", sensor_type_name(row.sensor_type)}, {"location", row.location},
                    {"value", row.value}, {"timestamp", row.timestamp_ms}});
            }
            res->writeHeader("Content-Type", "application/json")
               ->writeHeader("Access-Control-Allow-Origin", "*")->end(result.dump());
        } catch (const std::exception& e) {
            res->writeStatus("500")->end(json{{"error", e.what()}}.dump());
        }
    });

    app.get("/api/pump/:id/spectrum", [&ch_writer](auto* res, auto* req) {
        try {
            int pump_id = std::stoi(std::string(req->getParameter("id")));
            std::string qstr(req->getQuery().data(), req->getQuery().length());
            auto eq = qstr.find("sensor_id=");
            if (eq == std::string::npos) {
                res->writeStatus("400")->end(json{{"error", "sensor_id required"}}.dump());
                return;
            }
            auto amp = qstr.find('&', eq);
            uint16_t sid = static_cast<uint16_t>(std::stoi(
                qstr.substr(eq + 10, amp == std::string::npos ? std::string::npos : amp - eq - 10)));
            auto sp = ch_writer.query_spectrum(static_cast<uint8_t>(pump_id), sid);
            res->writeHeader("Content-Type", "application/json")
               ->writeHeader("Access-Control-Allow-Origin", "*")->end(json{
                   {"pump_id", pump_id}, {"sensor_id", sid},
                   {"fft_data", sp.fft_data}, {"envelope_data", sp.envelope_data},
                   {"order_data", sp.order_data}, {"dominant_freq", sp.dominant_freq},
                   {"rms_value", sp.rms_value}, {"peak_value", sp.peak_value},
                   {"crest_factor", sp.crest_factor}, {"kurtosis", sp.kurtosis}
               }.dump());
        } catch (const std::exception& e) {
            res->writeStatus("500")->end(json{{"error", e.what()}}.dump());
        }
    });

    app.get("/api/pump/:id/diagnosis", [&ch_writer](auto* res, auto* req) {
        try {
            int pump_id = std::stoi(std::string(req->getParameter("id")));
            auto d = ch_writer.query_latest_diagnosis(static_cast<uint8_t>(pump_id));
            res->writeHeader("Content-Type", "application/json")
               ->writeHeader("Access-Control-Allow-Origin", "*")->end(json{
                   {"pump_id", pump_id}, {"diagnosis_time", d.diagnosis_time_ms},
                   {"fault_type", fault_type_name(d.fault_type)}, {"confidence", d.confidence},
                   {"severity", severity_name(d.severity)}, {"affected_sensors", d.affected_sensors},
                   {"details", d.details}, {"model_version", d.model_version}
               }.dump());
        } catch (const std::exception& e) {
            res->writeStatus("500")->end(json{{"error", e.what()}}.dump());
        }
    });

    app.get("/api/pump/:id/prediction", [&ch_writer](auto* res, auto* req) {
        try {
            int pump_id = std::stoi(std::string(req->getParameter("id")));
            auto p = ch_writer.query_latest_prediction(static_cast<uint8_t>(pump_id));
            res->writeHeader("Content-Type", "application/json")
               ->writeHeader("Access-Control-Allow-Origin", "*")->end(json{
                   {"pump_id", pump_id}, {"prediction_time", p.prediction_time_ms},
                   {"rul_days", p.rul_days}, {"health_index", p.health_index},
                   {"temp_change_rate", p.temp_change_rate}, {"vibration_trend", p.vibration_trend},
                   {"confidence", p.confidence}, {"model_version", p.model_version}
               }.dump());
        } catch (const std::exception& e) {
            res->writeStatus("500")->end(json{{"error", e.what()}}.dump());
        }
    });

    app.get("/api/alerts", [&ch_writer](auto* res, auto* req) {
        try {
            auto alerts = ch_writer.query_active_alerts();
            json result = json::array();
            for (const auto& a : alerts) {
                result.push_back(json{{"alert_id", a.alert_id}, {"pump_id", a.pump_id},
                    {"alert_time", a.alert_time_ms}, {"alert_level", a.alert_level},
                    {"message", a.message}, {"fault_type", fault_type_name(a.fault_type)},
                    {"acknowledged", a.acknowledged}, {"power_reduced", a.power_reduced}});
            }
            res->writeHeader("Content-Type", "application/json")
               ->writeHeader("Access-Control-Allow-Origin", "*")->end(result.dump());
        } catch (const std::exception& e) {
            res->writeStatus("500")->end(json{{"error", e.what()}}.dump());
        }
    });

    app.post("/api/alerts/:id/acknowledge", [&ch_writer, &alarm_agent](auto* res, auto* req) {
        try {
            std::string alert_id(req->getParameter("id"));
            if (alert_id.empty()) {
                res->writeStatus("400")->end(json{{"error", "Alert ID required"}}.dump());
                return;
            }
            ch_writer.acknowledge_alert(alert_id);
            alarm_agent.acknowledge_alert(alert_id);
            res->writeHeader("Content-Type", "application/json")
               ->end(json{{"alert_id", alert_id}, {"acknowledged", true}}.dump());
        } catch (const std::exception& e) {
            res->writeStatus("500")->end(json{{"error", e.what()}}.dump());
        }
    });

    app.get("/api/maintenance", [&ch_writer](auto* res, auto* req) {
        try {
            auto orders = ch_writer.query_maintenance_orders();
            json result = json::array();
            for (const auto& o : orders) {
                result.push_back(json{{"order_id", o.order_id}, {"pump_id", o.pump_id},
                    {"created_time", o.created_time_ms}, {"rul_days", o.rul_days},
                    {"fault_type", fault_type_name(o.fault_type)}, {"description", o.description},
                    {"status", o.status}, {"priority", o.priority}});
            }
            res->writeHeader("Content-Type", "application/json")
               ->writeHeader("Access-Control-Allow-Origin", "*")->end(result.dump());
        } catch (const std::exception& e) {
            res->writeStatus("500")->end(json{{"error", e.what()}}.dump());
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
    }).onOpen([&ws_connections, &ws_connections_mutex, &ws_conn_gauge](auto* ws) {
        auto conn_id = next_conn_id();
        ws->getUserData()->conn_id = conn_id;
        {
            std::lock_guard<std::mutex> lock(ws_connections_mutex);
            ws_connections[conn_id] = ws;
        }
        ws_conn_gauge.Increment();
        json hello = {{"topic", "connected"}, {"data", {{"conn_id", conn_id}, {"message", "Pump Monitor WS"}}}};
        ws->send(hello.dump(), uWS::OpCode::TEXT);
    }).onMessage([&shared_state](auto* ws, std::string_view message, uWS::OpCode opCode) {
        try {
            auto msg = json::parse(message);
            if (msg.contains("action")) {
                std::string action = msg["action"];
                if (action == "subscribe" && msg.contains("topics")) {
                    for (const auto& t : msg["topics"]) ws->subscribe(t.get<std::string>());
                } else if (action == "unsubscribe" && msg.contains("topics")) {
                    for (const auto& t : msg["topics"]) ws->unsubscribe(t.get<std::string>());
                } else if (action == "ping") {
                    ws->send(json{{"topic", "pong"}, {"data", nullptr}}.dump(), uWS::OpCode::TEXT);
                }
            }
        } catch (const json::parse_error&) {}
    }).onClose([&ws_connections, &ws_connections_mutex, &ws_conn_gauge](auto* ws, int code, std::string_view) {
        auto conn_id = ws->getUserData()->conn_id;
        std::lock_guard<std::mutex> lock(ws_connections_mutex);
        ws_connections.erase(conn_id);
        ws_conn_gauge.Decrement();
    }).onUpgrade([](auto* res, auto* req, auto* context) {
        res->template upgrade<PerSocketData>({}, req->getHeader("sec-websocket-key"),
            req->getHeader("sec-websocket-protocol"), req->getHeader("sec-websocket-extensions"), context);
    });

    app.any("/*", [](auto* res, auto* req) {
        res->writeStatus("404")->writeHeader("Content-Type", "application/json")
           ->end(json{{"error", "Not found"}}.dump());
    });

    std::thread ws_broadcast_thread([&]() {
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
    });

    spdlog::info("Starting HTTP/WebSocket server on port {}", config.http_port);
    app.listen(config.http_port, [&](auto* listen_socket) {
        if (listen_socket) {
            spdlog::info("Server listening on port {}", config.http_port);
        } else {
            spdlog::error("Failed to listen on port {}", config.http_port);
            g_running.store(false);
        }
    }).run();

    spdlog::info("Shutting down...");
    g_running.store(false);

    ethercat.stop();
    diagnoser.stop();
    predictor.stop();
    alarm_agent.stop();
    shared_state->shutdown_ws();

    ch_thread.join();
    sensor_broadcast_thread.join();
    ws_broadcast_thread.join();

    spdlog::info("Server shutdown complete");
    return 0;
}
