import socket
import struct
import time
import json
import math
import random
import threading
import argparse
import os
from dataclasses import dataclass
from enum import IntEnum
from typing import List, Dict, Optional
import numpy as np


class SensorType(IntEnum):
    VIBRATION = 1
    TEMPERATURE = 2
    DISPLACEMENT = 3
    SPEED = 4
    CURRENT = 5


class FaultMode(IntEnum):
    NORMAL = 0
    INNER_RACE = 1
    OUTER_RACE = 2
    ROLLING_ELEMENT = 3
    SEAL_FAILURE = 4


SENSOR_LAYOUT = {
    "bearing_de": {
        "vibration": [1, 2, 3, 4, 5, 6],
        "temperature": [1, 2, 3],
        "displacement": [1, 2],
    },
    "bearing_nde": {
        "vibration": [7, 8, 9, 10, 11, 12],
        "temperature": [4, 5, 6],
        "displacement": [3, 4],
    },
    "seal": {
        "vibration": [13, 14, 15, 16],
        "temperature": [7, 8],
        "displacement": [5, 6],
    },
    "motor": {
        "vibration": [17, 18, 19, 20, 21, 22],
        "temperature": [9, 10, 11, 12, 13],
        "current": [1, 2, 3, 4, 5, 6, 7, 8],
    },
    "flywheel": {
        "vibration": [23, 24, 25, 26],
        "temperature": [14, 15],
        "displacement": [7, 8],
    },
    "shaft_impeller": {
        "vibration": [27, 28, 29, 30],
        "temperature": [16],
        "speed": [1, 2, 3, 4],
    },
}

TYPE_OFFSETS = {
    "vibration": 0,
    "temperature": 24,
    "displacement": 40,
    "speed": 48,
    "current": 52,
}

FAULT_NAMES = {
    FaultMode.NORMAL: "Normal",
    FaultMode.INNER_RACE: "Inner Race Defect",
    FaultMode.OUTER_RACE: "Outer Race Defect",
    FaultMode.ROLLING_ELEMENT: "Rolling Element Defect",
    FaultMode.SEAL_FAILURE: "Seal Failure",
}


@dataclass
class PumpConfig:
    pump_id: int
    base_rpm: float = 1490.0
    fault_mode: FaultMode = FaultMode.NORMAL
    fault_severity: float = 0.0
    degradation_factor: float = 1.0


class SignalGenerator:
    def __init__(self, pump: PumpConfig):
        self.pump = pump
        self.sampling_rate = 1000.0
        self.t = 0.0
        self.dt = 0.1
        self.rng = random.Random(pump.pump_id * 42)

        self.bpf = self._bearing_freq(pump.base_rpm)
        self.fault_freqs = self._compute_fault_freqs()

        self._vibration_phase = {s: self.rng.uniform(0, 2 * math.pi) for s in range(1, 31)}
        self._temp_drift_phase = self.rng.uniform(0, 2 * math.pi)

    def _bearing_freq(self, rpm: float) -> dict:
        fr = rpm / 60.0
        n_rollers = 9
        d_roller = 0.0127
        d_pitch = 0.0765
        contact_angle = math.radians(15.9)
        bpfi = (n_rollers / 2.0) * (1.0 + d_roller / d_pitch * math.cos(contact_angle)) * fr
        bpfo = (n_rollers / 2.0) * (1.0 - d_roller / d_pitch * math.cos(contact_angle)) * fr
        bsf = (d_pitch / (2.0 * d_roller)) * (1.0 - (d_roller / d_pitch * math.cos(contact_angle))**2) * fr
        ftf = 0.5 * (1.0 - d_roller / d_pitch * math.cos(contact_angle)) * fr
        return {"bpfi": bpfi, "bpfo": bpfo, "bsf": bsf, "ftf": ftf, "fr": fr}

    def _compute_fault_freqs(self) -> list:
        freqs = []
        if self.pump.fault_mode == FaultMode.INNER_RACE:
            base_amp = 0.5 + self.pump.fault_severity * 2.0
            freqs = [(self.bpf["bpfi"], base_amp, h) for h in range(1, 8)]
        elif self.pump.fault_mode == FaultMode.OUTER_RACE:
            base_amp = 0.4 + self.pump.fault_severity * 1.8
            freqs = [(self.bpf["bpfo"], base_amp, h) for h in range(1, 8)]
        elif self.pump.fault_mode == FaultMode.ROLLING_ELEMENT:
            base_amp = 0.3 + self.pump.fault_severity * 1.5
            freqs = [(self.bpf["bsf"], base_amp, h) for h in range(1, 6)]
        elif self.pump.fault_mode == FaultMode.SEAL_FAILURE:
            base_amp = 0.2 + self.pump.fault_severity * 1.0
            freqs = [(self.bpf["fr"] * 0.5, base_amp, 1)]
        return freqs

    def _vibration_signal(self, sensor_id: int, location: str) -> float:
        phase = self._vibration_phase.get(sensor_id, 0.0)
        base_amp = 0.5 + 0.3 * math.sin(2 * math.pi * 0.01 * self.t + phase)
        signal = base_amp * math.sin(2 * math.pi * self.bpf["fr"] * self.t + phase)

        for harmonic in range(2, 6):
            signal += (base_amp / harmonic) * math.sin(
                2 * math.pi * self.bpf["fr"] * harmonic * self.t + phase + self.rng.gauss(0, 0.1)
            )

        noise = self.rng.gauss(0, 0.1)

        fault_signal = 0.0
        for fault_freq, fault_amp, harmonic_order in self.fault_freqs:
            is_relevant = False
            if self.pump.fault_mode == FaultMode.INNER_RACE and "bearing" in location:
                is_relevant = True
            elif self.pump.fault_mode == FaultMode.OUTER_RACE and "bearing" in location:
                is_relevant = True
            elif self.pump.fault_mode == FaultMode.ROLLING_ELEMENT and "bearing" in location:
                is_relevant = True
            elif self.pump.fault_mode == FaultMode.SEAL_FAILURE and "seal" in location:
                is_relevant = True

            if is_relevant:
                amp_mod = (fault_amp / harmonic_order) * self.pump.fault_severity * self.pump.degradation_factor
                ring_freq = 3000.0 + self.rng.gauss(0, 100)
                period = 1.0 / max(fault_freq, 0.1)
                decay = math.exp(-30.0 * (self.t % period))
                fault_signal += amp_mod * decay * math.sin(
                    2 * math.pi * fault_freq * harmonic_order * self.t + self.rng.gauss(0, 0.05)
                )
                fault_signal += amp_mod * 0.3 * decay * math.sin(2 * math.pi * ring_freq * self.t)

        return signal + fault_signal + noise

    def _temperature_signal(self, sensor_id: int, location: str) -> float:
        base_temp = {"bearing": 65.0, "seal": 55.0, "motor": 75.0, "flywheel": 45.0, "shaft": 50.0}
        loc_key = "bearing"
        for k in base_temp:
            if k in location:
                loc_key = k
                break

        base = base_temp.get(loc_key, 60.0)
        drift = 2.0 * math.sin(2 * math.pi * 0.001 * self.t + self._temp_drift_phase)
        noise = self.rng.gauss(0, 0.5)

        fault_heat = 0.0
        if self.pump.fault_mode != FaultMode.NORMAL:
            if (self.pump.fault_mode == FaultMode.SEAL_FAILURE and "seal" in location) or \
               (self.pump.fault_mode != FaultMode.SEAL_FAILURE and ("bearing" in location or "seal" in location)):
                fault_heat = self.pump.fault_severity * self.pump.degradation_factor * 15.0
                fault_heat += self.pump.fault_severity * self.pump.degradation_factor * 5.0 * math.sin(
                    2 * math.pi * 0.0005 * self.t
                )

        return base + drift + noise + fault_heat

    def _displacement_signal(self, sensor_id: int, location: str) -> float:
        base = 0.05 * math.sin(2 * math.pi * self.bpf["fr"] * self.t)
        noise = self.rng.gauss(0, 0.005)

        fault_disp = 0.0
        if self.pump.fault_mode != FaultMode.NORMAL and ("bearing" in location or "seal" in location):
            fault_disp = self.pump.fault_severity * self.pump.degradation_factor * 0.02 * math.sin(
                2 * math.pi * self.bpf["fr"] * 2 * self.t
            )

        return base + noise + fault_disp

    def _speed_signal(self, sensor_id: int) -> float:
        jitter = self.rng.gauss(0, 2.0)
        if self.pump.fault_mode != FaultMode.NORMAL:
            jitter += self.pump.fault_severity * 5.0 * math.sin(2 * math.pi * 0.5 * self.t)
        return self.pump.base_rpm + jitter

    def _current_signal(self, sensor_id: int) -> float:
        base_current = 85.0 + 5.0 * math.sin(2 * math.pi * 50.0 * self.t)
        noise = self.rng.gauss(0, 1.0)
        if self.pump.fault_mode != FaultMode.NORMAL:
            noise += self.pump.fault_severity * self.pump.degradation_factor * 8.0 * math.sin(
                2 * math.pi * self.bpf["fr"] * self.t
            )
        return base_current + noise

    def generate(self) -> List[dict]:
        readings = []
        self.t += self.dt
        ts_ms = int(time.time() * 1000)
        base_offset = (self.pump.pump_id - 1) * 60

        for location, sensors in SENSOR_LAYOUT.items():
            for sensor_id in sensors.get("vibration", []):
                global_id = base_offset + TYPE_OFFSETS["vibration"] + sensor_id
                val = self._vibration_signal(sensor_id, location)
                readings.append({
                    "pump_id": self.pump.pump_id,
                    "sensor_id": global_id,
                    "sensor_type": SensorType.VIBRATION,
                    "location": location,
                    "value": round(val, 4),
                    "timestamp": ts_ms,
                })

            for sensor_id in sensors.get("temperature", []):
                global_id = base_offset + TYPE_OFFSETS["temperature"] + sensor_id
                val = self._temperature_signal(sensor_id, location)
                readings.append({
                    "pump_id": self.pump.pump_id,
                    "sensor_id": global_id,
                    "sensor_type": SensorType.TEMPERATURE,
                    "location": location,
                    "value": round(val, 4),
                    "timestamp": ts_ms,
                })

            for sensor_id in sensors.get("displacement", []):
                global_id = base_offset + TYPE_OFFSETS["displacement"] + sensor_id
                val = self._displacement_signal(sensor_id, location)
                readings.append({
                    "pump_id": self.pump.pump_id,
                    "sensor_id": global_id,
                    "sensor_type": SensorType.DISPLACEMENT,
                    "location": location,
                    "value": round(val, 4),
                    "timestamp": ts_ms,
                })

            for sensor_id in sensors.get("speed", []):
                global_id = base_offset + TYPE_OFFSETS["speed"] + sensor_id
                val = self._speed_signal(sensor_id)
                readings.append({
                    "pump_id": self.pump.pump_id,
                    "sensor_id": global_id,
                    "sensor_type": SensorType.SPEED,
                    "location": location,
                    "value": round(val, 4),
                    "timestamp": ts_ms,
                })

            for sensor_id in sensors.get("current", []):
                global_id = base_offset + TYPE_OFFSETS["current"] + sensor_id
                val = self._current_signal(sensor_id)
                readings.append({
                    "pump_id": self.pump.pump_id,
                    "sensor_id": global_id,
                    "sensor_type": SensorType.CURRENT,
                    "location": location,
                    "value": round(val, 4),
                    "timestamp": ts_ms,
                })

        return readings


def encode_packet(readings: List[dict]) -> bytes:
    payload = json.dumps({
        "readings": readings,
        "frame_count": len(readings),
    }, separators=(',', ':')).encode('utf-8')
    ts_ms = int(time.time() * 1000) & 0xFFFFFFFF
    header = struct.pack('!HHI', 0xECA7, len(readings), ts_ms)
    return header + payload


class EtherCATSimulator:
    def __init__(self, host: str = "127.0.0.1", port: int = 5000,
                 interval_ms: int = 100, fault_config: Optional[Dict] = None):
        self.host = host
        self.port = port
        self.interval_ms = interval_ms
        self.running = False
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)

        fault_config = fault_config or {}
        self.pumps: List[PumpConfig] = []
        for i in range(1, 5):
            fc = fault_config.get(str(i), fault_config.get(i, {}))
            pump = PumpConfig(
                pump_id=i,
                fault_mode=FaultMode(fc.get("fault_mode", 0)),
                fault_severity=fc.get("fault_severity", 0.0),
                degradation_factor=fc.get("degradation_factor", 1.0),
            )
            self.pumps.append(pump)

        self.generators = [SignalGenerator(p) for p in self.pumps]
        self.stats = {"packets_sent": 0, "readings_sent": 0, "errors": 0}
        self._stats_lock = threading.Lock()

    def start(self):
        self.running = True
        total_sensors = sum(len(g.generate()) for g in self.generators) // max(len(self.generators), 1)
        print(f"[EtherCAT Sim] Starting simulator -> {self.host}:{self.port}")
        print(f"[EtherCAT Sim] Interval: {self.interval_ms}ms, Pumps: {len(self.pumps)}, "
              f"Sensors/pump: ~{total_sensors}")
        for p in self.pumps:
            fault_name = FAULT_NAMES.get(FaultMode(p.fault_mode), "Unknown")
            status = f"Pump#{p.pump_id}: {fault_name}"
            if p.fault_mode != FaultMode.NORMAL:
                status += f" severity={p.fault_severity:.2f} deg={p.degradation_factor:.2f}"
            print(f"  {status}")

        threads = []
        for gen in self.generators:
            t = threading.Thread(target=self._send_loop, args=(gen,), daemon=True)
            t.start()
            threads.append(t)

        try:
            while self.running:
                time.sleep(1.0)
                with self._stats_lock:
                    print(f"[EtherCAT Sim] Stats: packets={self.stats['packets_sent']}, "
                          f"readings={self.stats['readings_sent']}, errors={self.stats['errors']}")
        except KeyboardInterrupt:
            print("\n[EtherCAT Sim] Stopping...")
            self.running = False

    def _send_loop(self, generator: SignalGenerator):
        while self.running:
            try:
                readings = generator.generate()
                packet = encode_packet(readings)
                self.sock.sendto(packet, (self.host, self.port))
                with self._stats_lock:
                    self.stats["packets_sent"] += 1
                    self.stats["readings_sent"] += len(readings)
            except Exception as e:
                with self._stats_lock:
                    self.stats["errors"] += 1
                print(f"[EtherCAT Sim] Error: {e}")

            time.sleep(self.interval_ms / 1000.0)

    def stop(self):
        self.running = False
        self.sock.close()


def load_fault_config(path: str) -> Dict:
    if not path or not os.path.exists(path):
        return {}
    with open(path, 'r') as f:
        return json.load(f)


def main():
    parser = argparse.ArgumentParser(description="EtherCAT Simulator for Pump Monitoring System")
    parser.add_argument("--host", default="127.0.0.1", help="Backend UDP host (default: 127.0.0.1)")
    parser.add_argument("--port", type=int, default=5000, help="Backend UDP port (default: 5000)")
    parser.add_argument("--interval", type=int, default=100, help="Send interval in ms (default: 100)")
    parser.add_argument("--num-pumps", type=int, default=4, help="Number of pumps to simulate (default: 4)")
    parser.add_argument("--fault-pump", type=int, default=0,
                        help="Pump ID to inject fault (1-4), 0=none")
    parser.add_argument("--fault-type", type=int, default=0,
                        help="Fault type: 0=Normal 1=InnerRace 2=OuterRace 3=RollingElement 4=SealFailure")
    parser.add_argument("--fault-severity", type=float, default=0.5,
                        help="Fault severity 0.0-1.0 (default: 0.5)")
    parser.add_argument("--degradation", type=float, default=1.0,
                        help="Degradation factor (default: 1.0)")
    parser.add_argument("--fault-config", default="",
                        help="Path to JSON fault config file (overrides --fault-pump etc.)")
    parser.add_argument("--duration", type=int, default=0,
                        help="Run duration in seconds, 0=infinite (default: 0)")
    args = parser.parse_args()

    if args.fault_config:
        fault_config = load_fault_config(args.fault_config)
        print(f"[EtherCAT Sim] Loaded fault config from {args.fault_config}")
    elif args.fault_pump > 0:
        fault_config = {
            str(args.fault_pump): {
                "fault_mode": args.fault_type,
                "fault_severity": args.fault_severity,
                "degradation_factor": args.degradation,
            }
        }
    else:
        fault_config = {}

    sim = EtherCATSimulator(
        host=args.host,
        port=args.port,
        interval_ms=args.interval,
        fault_config=fault_config,
    )

    if args.duration > 0:
        import threading as _thr

        def _duration_watcher():
            time.sleep(args.duration)
            print(f"\n[EtherCAT Sim] Duration {args.duration}s reached, stopping...")
            sim.running = False

        t = _thr.Thread(target=_duration_watcher, daemon=True)
        t.start()

    sim.start()


if __name__ == "__main__":
    main()
