# 核电站主泵状态监测与智能故障诊断系统

## 系统架构

```
┌─────────────────────────────────────────────────────────────────┐
│                        Nginx (:3000)                            │
│  ┌─────────────────┐  ┌──────────────────────────────────────┐ │
│  │  Static Frontend │  │  Reverse Proxy /ws → :8080, /api →  │ │
│  │  Gzip + Cache   │  │  :8080                               │ │
│  └─────────────────┘  └──────────────────────────────────────┘ │
└──────────────────────┬──────────────────────────────────────────┘
                       │
┌──────────────────────▼──────────────────────────────────────────┐
│                   pump_server (:8080/:9090/:5000)               │
│  ┌──────────────┐  ┌──────────────┐  ┌───────────────────────┐ │
│  │ EtherCAT     │  │ Fault        │  │ Lifetime              │ │
│  │ Driver       │──▶ Diagnoser   │  │ Predictor             │ │
│  │ UDP:5000     │  │ CNN+Feature  │  │ ExpSmooth+WorkOrder   │ │
│  │ Ring Buffer  │  │ Fusion       │  │ RUL + HealthIndex     │ │
│  └──────┬───────┘  └──────┬───────┘  └──────────┬────────────┘ │
│         │                 │                      │              │
│         │    ┌────────────▼──────────────────────▼──────────┐   │
│         │    │           Alarm Agent                       │   │
│         │    │  Alert Eval → MQTT Push → Auto Power Reduce │   │
│         │    └─────────────────────────────────────────────┘   │
│         │                                                       │
│  ┌──────▼───────┐  ┌─────────────────────────────────────────┐ │
│  │ ClickHouse   │  │ Prometheus Metrics (:9090)              │ │
│  │ Writer       │  │ sensor_total, diagnosis_total, rul_days │ │
│  │ Batch Write  │  │ health_index, alerts_total, ws_conns    │ │
│  └──────────────┘  └─────────────────────────────────────────┘ │
│  ┌──────────────────────────────────────────────────────────┐   │
│  │ spdlog: [main] [ethercat] [diagnoser] [predictor] [alarm]│   │
│  └──────────────────────────────────────────────────────────┘   │
└──────────────────────┬──────────────────────────────────────────┘
                       │
         ┌─────────────┼─────────────┐
         ▼             ▼             ▼
┌────────────┐ ┌────────────┐ ┌──────────────┐
│ ClickHouse │ │ Mosquitto  │ │ EtherCAT Sim │
│ :9000/:8123│ │ :1883      │ │ UDP→:5000    │
│ Part+TTL   │ │ QoS 2      │ │ 4泵60传感器  │
└────────────┘ └────────────┘ └──────────────┘
```

## 模块职责

| 模块 | 文件 | 职责 |
|------|------|------|
| **EtherCAT Driver** | `backend/include/ethercat_driver.h`, `backend/src/ethercat_driver.cpp` | UDP数据接收、环形缓冲区、原子CAS防竞态、帧解析 |
| **Fault Diagnoser** | `backend/include/fault_diagnoser.h`, `backend/src/fault_diagnoser.cpp` | 轴承特征频率→包络谱→角域重采样→CNN推理→特征融合→严重度 |
| **Lifetime Predictor** | `backend/include/lifetime_predictor.h`, `backend/src/lifetime_predictor.cpp` | 指数平滑退化预测、RUL估算、工单自动生成 |
| **Alarm Agent** | `backend/include/alarm_agent.h`, `backend/src/alarm_agent.cpp` | 告警评估、MQTT QoS2推送、离线队列、自动降功率 |
| **Common Types** | `backend/include/common.h` | SensorReading, DiagnosisResult, PredictionResult, AlertEvent, WorkOrder, PumpStatus |
| **Main Orchestrator** | `backend/src/main.cpp` | 模块创建、回调接线、HTTP/WS服务器、Prometheus指标 |
| **3D Viewer** | `frontend/src/pump_3d_viewer.js` | THREE.js泵体模型、热力图、传感器标记、射线拾取 |
| **Diagnosis Panel** | `frontend/src/diagnosis_panel.js` | WebSocket管理、面板更新、Canvas图表、告警通知 |
| **CNN Config** | `backend/config/model_config.json` | CNN卷积核权重、轴承参数、信号处理参数、融合权重 |

## 快速部署

### 前置条件

- Docker 20.10+ 和 Docker Compose v2+
- 4 GB+ 可用内存
- 2 CPU 核心+

### 一键启动

```bash
git clone <repo-url> && cd pump_monitor
docker compose up -d
```

服务启动后访问：
- 前端界面: http://localhost:3000
- 后端 API: http://localhost:8080/api/pumps
- Prometheus 指标: http://localhost:9090/metrics
- ClickHouse HTTP: http://localhost:8123

### 查看日志

```bash
docker compose logs -f pump_server
docker compose logs -f ethercat_sim
```

### 停止服务

```bash
docker compose down
docker compose down -v   # 同时删除数据卷
```

## 本地开发（不使用Docker）

### 编译C++后端

```bash
mkdir build && cd build
cmake .. -DCMAKE_BUILD_TYPE=Release
cmake --build . -j$(nproc)
```

### 启动依赖服务

```bash
docker compose up -d clickhouse mosquitto
```

### 启动后端

```bash
./build/pump_server \
  --udp-port 5000 \
  --http-port 8080 \
  --metrics-port 9090 \
  --ch-host localhost \
  --ch-port 9000 \
  --ch-db pump_monitor \
  --mqtt-broker tcp://localhost:1883 \
  --config config/model_config.json
```

### 初始化ClickHouse表

```bash
docker exec -i pump_clickhouse clickhouse-client < scripts/clickhouse_init.sql
```

### 启动EtherCAT模拟器

```bash
pip install numpy
python scripts/ethercat_simulator.py --host 127.0.0.1 --port 5000 --interval 100
```

### 启动前端

```bash
cd frontend
python -m http.server 3000
```

## EtherCAT模拟器配置

### 命令行参数

| 参数 | 默认值 | 说明 |
|------|--------|------|
| `--host` | 127.0.0.1 | 后端UDP地址 |
| `--port` | 5000 | 后端UDP端口 |
| `--interval` | 100 | 发送间隔(毫秒) |
| `--fault-pump` | 0 | 注入故障的泵编号(1-4, 0=无) |
| `--fault-type` | 0 | 故障类型(0=正常 1=内圈 2=外圈 3=滚动体 4=密封) |
| `--fault-severity` | 0.5 | 故障严重度(0.0-1.0) |
| `--degradation` | 1.0 | 退化因子 |
| `--fault-config` | | JSON故障配置文件路径 |
| `--duration` | 0 | 运行时长(秒), 0=无限 |

### 故障类型说明

| 编号 | 类型 | 特征信号 |
|------|------|---------|
| 0 | Normal | 正常运行信号，基频+谐波+噪声 |
| 1 | Inner Race | BPFI特征频率冲击+高频共振衰减 |
| 2 | Outer Race | BPFO特征频率冲击+高频共振衰减 |
| 3 | Rolling Element | BSF特征频率冲击+包络调制 |
| 4 | Seal Failure | 半频涡动+温度异常升高+低频调制 |

### JSON故障配置文件

```json
{
    "1": {"fault_mode": 0, "fault_severity": 0.0, "degradation_factor": 1.0},
    "2": {"fault_mode": 1, "fault_severity": 0.5, "degradation_factor": 1.2},
    "3": {"fault_mode": 2, "fault_severity": 0.3, "degradation_factor": 1.0},
    "4": {"fault_mode": 4, "fault_severity": 0.7, "degradation_factor": 1.5}
}
```

使用方式：

```bash
python scripts/ethercat_simulator.py --fault-config deploy/simulator/fault_config.json
```

### 传感器布局（每台泵60个传感器）

| 位置 | 振动 | 温度 | 位移 | 转速 | 电流 |
|------|------|------|------|------|------|
| bearing_de | 6 | 3 | 2 | - | - |
| bearing_nde | 6 | 3 | 2 | - | - |
| seal | 4 | 2 | 2 | - | - |
| motor | 6 | 5 | - | - | 8 |
| flywheel | 4 | 2 | 2 | - | - |
| shaft_impeller | 4 | 1 | - | 4 | - |

## API接口文档

### 泵状态

| 方法 | 路径 | 说明 |
|------|------|------|
| GET | `/api/pumps` | 获取所有泵状态列表 |
| GET | `/api/pump/:id/sensors` | 获取指定泵的传感器列表 |
| GET | `/api/pump/:id/data?sensor_id=&from=&to=` | 查询传感器历史数据 |
| GET | `/api/pump/:id/spectrum?sensor_id=` | 查询频谱分析数据 |
| GET | `/api/pump/:id/diagnosis` | 获取最新诊断结果 |
| GET | `/api/pump/:id/prediction` | 获取最新退化预测 |

### 告警

| 方法 | 路径 | 说明 |
|------|------|------|
| GET | `/api/alerts` | 获取活跃告警列表 |
| POST | `/api/alerts/:id/acknowledge` | 确认告警 |

### 维修工单

| 方法 | 路径 | 说明 |
|------|------|------|
| GET | `/api/maintenance` | 获取维修工单列表 |

### WebSocket

连接地址: `ws://localhost:8080/ws`

订阅主题:

```json
{"action": "subscribe", "topics": ["sensor_data", "diagnosis", "prediction", "alert"]}
```

推送消息格式:

```json
{
    "topic": "diagnosis",
    "data": {
        "pump_id": 1,
        "fault_type": "inner_race",
        "confidence": 0.85,
        "severity": "moderate",
        "affected_sensors": [1, 2, 3],
        "details": "BPFI harmonic detected"
    },
    "ts": 1700000000000
}
```

### 响应示例

**GET /api/pumps**

```json
[
    {
        "pump_id": 1,
        "name": "PUMP-1",
        "status": "normal",
        "health_index": 0.92,
        "fault_type": "normal",
        "severity": "none",
        "rul_days": 342.5,
        "last_update_ms": 1700000000000
    }
]
```

**GET /api/pump/1/diagnosis**

```json
{
    "pump_id": 1,
    "diagnosis_time": 1700000000000,
    "fault_type": "inner_race",
    "confidence": 0.87,
    "severity": "moderate",
    "affected_sensors": [1, 2, 3, 4],
    "details": "BPFI=134.2Hz harmonic pattern detected at bearing_de",
    "model_version": "cnn_v1"
}
```

**GET /api/pump/1/prediction**

```json
{
    "pump_id": 1,
    "prediction_time": 1700000000000,
    "rul_days": 87.3,
    "health_index": 0.76,
    "temp_change_rate": 0.012,
    "vibration_trend": 0.034,
    "confidence": 0.82,
    "model_version": "exp_smooth_v1"
}
```

## Prometheus指标

访问 `http://localhost:9090/metrics` 获取：

| 指标 | 类型 | 标签 | 说明 |
|------|------|------|------|
| `pump_sensor_readings_total` | Counter | - | 接收传感器读数总数 |
| `pump_diagnosis_total` | Counter | pump_id, fault_type, severity | 诊断执行次数 |
| `pump_prediction_rul_days` | Gauge | pump_id | 剩余使用寿命(天) |
| `pump_health_index` | Gauge | pump_id | 健康指数(0-1) |
| `pump_alerts_total` | Counter | pump_id, level | 告警触发次数 |
| `pump_ws_connections` | Gauge | - | WebSocket连接数 |
| `pump_ch_writes_total` | Counter | - | ClickHouse写入批次数 |
| `pump_ch_write_errors_total` | Counter | - | ClickHouse写入错误数 |

## ClickHouse数据分区与TTL

| 表 | 分区策略 | TTL | 说明 |
|----|---------|-----|------|
| sensor_raw | toYYYYMMDD(timestamp) | 90天 | 按日分区，高频原始数据 |
| vibration_spectrum | toYYYYMMDD(timestamp) | 30天 | 频谱数据量大，短期保留 |
| fault_diagnosis | toYYYYMM(diagnosis_time) | 180天 | 诊断结果按月分区 |
| degradation_prediction | toYYYYMM(prediction_time) | 365天 | 预测结果长期保留 |
| alerts | toYYYYMM(alert_time) | 365天 | 告警记录长期保留 |
| maintenance_orders | toYYYYMM(created_time) | 365天 | 维修工单长期保留 |

## MQTT配置

Mosquitto Broker配置：
- 监听端口: 1883
- 最大QoS: 2 (精确一次交付)
- 持久化: 启用，1800秒自动保存
- 最大离线消息: 1000条
- 最大在飞消息: 20条

告警推送主题格式:
- `pump/{pump_id}/alert` — 告警通知
- `pump/{pump_id}/diagnosis` — 诊断结果
- `pump/{pump_id}/maintenance` — 维修工单
- `pump/{pump_id}/power` — 功率控制指令

## 前端缓存策略

| 资源类型 | 策略 | 说明 |
|---------|------|------|
| index.html | no-cache | 每次验证新鲜度 |
| .js/.css | 7天 + immutable | 版本化静态资源 |
| 图片/字体 | 7天 + immutable | 长期缓存 |
| Gzip | 启用 | 压缩级别6，最小256字节 |

## CNN模型配置

模型参数从 `backend/config/model_config.json` 加载：

```json
{
    "cnn": {
        "input_size": 64,
        "conv1": {"kernel_size": 7, "weights": [...], "bias": 0.0},
        "conv2": {"kernel_size": 5, "weights": [...], "bias": 0.0},
        "fc1_size": 32, "fc2_size": 5
    },
    "bearing": {
        "n_rollers": 9, "d_roller": 0.0127,
        "d_pitch": 0.0765, "contact_angle_deg": 15.9
    },
    "signal_processing": {
        "sampling_rate": 1000.0, "envelope_alpha": 0.05,
        "samples_per_rev": 64, "min_samples": 256, "max_buffer": 1024
    },
    "fusion": {"cnn_weight": 0.6, "feature_weight": 0.4},
    "severity": {
        "rms_thresholds": [2.0, 4.0, 6.0],
        "conf_thresholds": [0.5, 0.7, 0.8]
    }
}
```

## 项目结构

```
.
├── backend/
│   ├── config/model_config.json
│   ├── include/
│   │   ├── common.h
│   │   ├── ethercat_driver.h
│   │   ├── fault_diagnoser.h
│   │   ├── lifetime_predictor.h
│   │   ├── alarm_agent.h
│   │   ├── clickhouse_writer.h
│   │   └── ws_broadcast.h
│   └── src/
│       ├── main.cpp
│       ├── ethercat_driver.cpp
│       ├── fault_diagnoser.cpp
│       ├── lifetime_predictor.cpp
│       ├── alarm_agent.cpp
│       ├── clickhouse_writer.cpp
│       └── ws_broadcast.cpp
├── frontend/
│   ├── index.html
│   └── src/
│       ├── app.js
│       ├── pump_3d_viewer.js
│       └── diagnosis_panel.js
├── scripts/
│   ├── clickhouse_init.sql
│   └── ethercat_simulator.py
├── deploy/
│   ├── clickhouse/config.xml, users.xml
│   ├── mosquitto/mosquitto.conf, passwd
│   ├── nginx/nginx.conf, gzip.conf
│   └── simulator/fault_config.json
├── Dockerfile
├── Dockerfile.simulator
├── docker-compose.yml
├── CMakeLists.txt
└── README.md
```
