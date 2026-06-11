FROM ubuntu:22.04 AS builder
RUN apt-get update && apt-get install -y --no-install-recommends \
    build-essential cmake git libssl-dev zlib1g-dev \
    && rm -rf /var/lib/apt/lists/*
WORKDIR /build
COPY CMakeLists.txt .
COPY backend/ backend/
COPY tests/ tests/
COPY third_party/ third_party/
RUN cmake -B build -DCMAKE_BUILD_TYPE=Release . && cmake --build build -j$(nproc)
RUN cmake --build build --target pump_tests -j$(nproc)

FROM ubuntu:22.04
RUN apt-get update && apt-get install -y --no-install-recommends \
    libssl3 zlib1g ca-certificates \
    && rm -rf /var/lib/apt/lists/*
WORKDIR /app
COPY --from=builder /build/build/pump_server .
COPY --from=builder /build/build/pump_tests .
COPY --from=builder /build/build/config/ config/
COPY scripts/clickhouse_init.sql scripts/clickhouse_init.sql
EXPOSE 8080 9090 5000/udp
CMD ["./pump_server", "--ch-host", "clickhouse", "--mqtt-broker", "tcp://mosquitto:1883", "--config", "config/model_config.json"]
