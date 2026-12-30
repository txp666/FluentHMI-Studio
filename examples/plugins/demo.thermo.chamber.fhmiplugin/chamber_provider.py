#!/usr/bin/env python3
"""FluentHMI Reference Sidecar Protocol Plugin (NDJSON-RPC 2.0 over stdio).

Simulates an environmental thermal-humidity test chamber (`demo.thermo.chamber`)
with smooth first-order thermal dynamics, realistic sensor micro-noise, humidity
coupling, and heater duty calculation. Uses Python 3 standard library only.
"""

import json
import math
import random
import sys
import time


ALL_POINTS = (
    "chamber.temp_pv",
    "chamber.temp_sv",
    "chamber.humidity_pv",
    "chamber.power_pct",
    "chamber.run",
)


class ChamberSimulator:
    def __init__(self) -> None:
        self.ambient_temp = 25.0
        self.temp_pv = 25.0
        self.temp_sv = 60.0
        self.humidity_pv = 50.0
        self.power_pct = 0.0
        self.run = True
        self.active_needs = list(ALL_POINTS)
        self.last_tick = time.monotonic()
        self.rng = random.Random(1702026)

    def step(self) -> None:
        now = time.monotonic()
        dt = max(0.0, min(now - self.last_tick, 5.0))
        self.last_tick = now

        if self.run:
            tau = 12.0  # first-order thermal time constant (seconds)
            alpha = 1.0 - math.exp(-dt / tau) if dt > 0.0 else 0.0
            error = self.temp_sv - self.temp_pv
            self.temp_pv += error * alpha
            # Proportional-like duty output in [0, 100]%
            base_duty = 18.0 + max(0.0, (self.temp_pv - self.ambient_temp) * 0.45)
            duty = base_duty + error * 4.2
            self.power_pct = max(0.0, min(100.0, duty))
        else:
            tau_cool = 25.0
            alpha = 1.0 - math.exp(-dt / tau_cool) if dt > 0.0 else 0.0
            self.temp_pv += (self.ambient_temp - self.temp_pv) * alpha
            self.power_pct = 0.0

        # Coupled humidity model: warmer air lowers relative humidity slightly
        target_rh = max(10.0, min(95.0, 58.0 - (self.temp_pv - self.ambient_temp) * 0.35))
        rh_alpha = 1.0 - math.exp(-dt / 15.0) if dt > 0.0 else 0.0
        self.humidity_pv += (target_rh - self.humidity_pv) * rh_alpha

    def read_value(self, address: str):
        if address == "chamber.temp_pv":
            return round(self.temp_pv + self.rng.uniform(-0.04, 0.04), 2)
        if address == "chamber.temp_sv":
            return round(self.temp_sv, 2)
        if address == "chamber.humidity_pv":
            val = max(0.0, min(100.0, self.humidity_pv + self.rng.uniform(-0.15, 0.15)))
            return round(val, 2)
        if address == "chamber.power_pct":
            return round(self.power_pct, 1)
        if address == "chamber.run":
            return bool(self.run)
        return None

    def set_needs(self, params: dict) -> int:
        raw_list = params.get("needs")
        if raw_list is None:
            raw_list = params.get("points")
        if isinstance(raw_list, list):
            parsed = []
            for item in raw_list:
                if isinstance(item, str) and item.strip():
                    parsed.append(item.strip())
                elif isinstance(item, dict):
                    addr = str(item.get("address", "")).strip()
                    if addr:
                        parsed.append(addr)
            self.active_needs = parsed
        return len(self.active_needs)

    def poll(self, params: dict) -> list:
        self.step()
        requested = []
        raw_list = params.get("needs")
        if raw_list is None:
            raw_list = params.get("points")
        if isinstance(raw_list, list) and raw_list:
            for item in raw_list:
                if isinstance(item, str) and item.strip():
                    requested.append(item.strip())
                elif isinstance(item, dict):
                    addr = str(item.get("address", "")).strip()
                    if addr:
                        requested.append(addr)
        else:
            requested = self.active_needs if self.active_needs else list(ALL_POINTS)

        ts_ms = int(time.time() * 1000)
        samples = []
        for addr in requested:
            val = self.read_value(addr)
            if val is None:
                samples.append(
                    {
                        "address": addr,
                        "value": None,
                        "quality": "bad",
                        "detail": f"unknown point: {addr}",
                        "timestampMs": ts_ms,
                    }
                )
            else:
                samples.append(
                    {
                        "address": addr,
                        "value": val,
                        "quality": "good",
                        "timestampMs": ts_ms,
                    }
                )
        return samples

    def write(self, address: str, value):
        if address == "chamber.temp_sv":
            try:
                num = float(value)
            except (TypeError, ValueError) as exc:
                raise ValueError(f"invalid numeric setpoint: {value!r}") from exc
            if not math.isfinite(num):
                raise ValueError("setpoint must be finite")
            self.temp_sv = max(-40.0, min(150.0, num))
            return True

        if address == "chamber.run":
            if isinstance(value, bool):
                self.run = value
            elif isinstance(value, (int, float)):
                self.run = value != 0
            elif isinstance(value, str):
                token = value.strip().lower()
                if token in ("1", "true", "on", "yes"):
                    self.run = True
                elif token in ("0", "false", "off", "no"):
                    self.run = False
                else:
                    raise ValueError(f"invalid boolean value: {value!r}")
            else:
                raise ValueError(f"invalid boolean value: {value!r}")
            return True

        if address in ALL_POINTS:
            raise ValueError(f"point {address} is read-only")
        raise ValueError(f"unknown point: {address}")


def configure_utf8_stdio() -> None:
    for stream in (sys.stdin, sys.stdout):
        reconfigure = getattr(stream, "reconfigure", None)
        if callable(reconfigure):
            reconfigure(encoding="utf-8")


def send(payload: dict) -> None:
    sys.stdout.write(json.dumps(payload, ensure_ascii=True) + "\n")
    sys.stdout.flush()


def main() -> int:
    configure_utf8_stdio()
    sim = ChamberSimulator()
    for raw_line in sys.stdin:
        line = raw_line.strip()
        if not line:
            continue
        try:
            req = json.loads(line)
        except json.JSONDecodeError as exc:
            send(
                {
                    "jsonrpc": "2.0",
                    "id": None,
                    "error": {"code": -32700, "message": f"Parse error: {exc}"},
                }
            )
            continue

        if not isinstance(req, dict):
            send(
                {
                    "jsonrpc": "2.0",
                    "id": None,
                    "error": {"code": -32600, "message": "Invalid Request"},
                }
            )
            continue

        req_id = req.get("id")
        method = req.get("method", "")
        params = req.get("params") if isinstance(req.get("params"), dict) else {}

        if method == "hello":
            send(
                {
                    "jsonrpc": "2.0",
                    "id": req_id,
                    "result": {
                        "protocolVersion": "1.0",
                        "pluginId": "demo.thermo.chamber",
                        "version": "1.0.0",
                        "capabilities": ["poll", "write"],
                    },
                }
            )
        elif method == "connect":
            send({"jsonrpc": "2.0", "id": req_id, "result": {"connected": True}})
        elif method == "disconnect":
            send({"jsonrpc": "2.0", "id": req_id, "result": {"disconnected": True}})
        elif method == "set_needs":
            count = sim.set_needs(params)
            send({"jsonrpc": "2.0", "id": req_id, "result": {"ok": True, "count": count}})
        elif method in ("poll", "read"):
            samples = sim.poll(params)
            send({"jsonrpc": "2.0", "id": req_id, "result": {"samples": samples}})
        elif method == "write":
            addr = str(params.get("address", "")).strip()
            try:
                sim.write(addr, params.get("value"))
            except ValueError as exc:
                send(
                    {
                        "jsonrpc": "2.0",
                        "id": req_id,
                        "error": {"code": -32602, "message": str(exc)},
                    }
                )
            else:
                send({"jsonrpc": "2.0", "id": req_id, "result": {"ok": True}})
        elif method == "ping":
            send({"jsonrpc": "2.0", "id": req_id, "result": {"ok": True, "pong": True}})
        elif method == "shutdown":
            send({"jsonrpc": "2.0", "id": req_id, "result": {"ok": True}})
            break
        else:
            send(
                {
                    "jsonrpc": "2.0",
                    "id": req_id,
                    "error": {"code": -32601, "message": f"Method not found: {method}"},
                }
            )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
