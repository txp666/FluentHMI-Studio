#!/usr/bin/env python3
"""FluentHMI L2 Reference EtherCAT CoE Slave Sidecar Plugin (NDJSON-RPC 2.0).

Simulates a CiA-402 EtherCAT servo drive and distributed I/O slave
(`demo.ethercat.slave`) with realistic AL state transitions, WKC counters,
distributed-clock jitter, fast first-order position tracking, and torque load
modeling. Uses Python 3 standard library only.
"""

import json
import math
import random
import sys
import time


ALL_POINTS = (
    "ecat.al_state",
    "ecat.wkc",
    "ecat.dc_jitter_ns",
    "sdo.0x6040.0",
    "sdo.0x6041.0",
    "sdo.0x607A.0",
    "sdo.0x6064.0",
    "sdo.0x6077.0",
    "pdo.do_clamp",
    "pdo.di_ready",
)

VALID_AL_STATES = (1, 2, 4, 8)  # INIT, PREOP, SAFEOP, OP


class EthercatSlaveSimulator:
    def __init__(self) -> None:
        self.al_state = 8  # OP
        self.control_word = 0x000F  # CiA-402 Operation Enabled
        self.target_pos = 0.0
        self.actual_pos = 0.0
        self.torque_pct = 18.0
        self.do_clamp = False
        self.active_needs = list(ALL_POINTS)
        self.last_tick = time.monotonic()
        self.rng = random.Random(1802026)

    def _is_op(self) -> bool:
        return self.al_state == 8

    def _is_drive_enabled(self) -> bool:
        return self._is_op() and (self.control_word & 0x000F) == 0x000F

    def step(self) -> None:
        now = time.monotonic()
        dt = max(0.0, min(now - self.last_tick, 2.0))
        self.last_tick = now

        if self._is_drive_enabled():
            # Fast first-order servo tracking: reaches target within ~280 ms.
            tau = 0.06
            error = self.target_pos - self.actual_pos
            if dt > 0.0:
                alpha = 1.0 - math.exp(-dt / tau)
                self.actual_pos += error * alpha
            if abs(self.target_pos - self.actual_pos) < 0.02:
                self.actual_pos = self.target_pos
            remaining = abs(self.target_pos - self.actual_pos)
            base_torque = 18.0 + (9.5 if self.do_clamp else 0.0)
            dynamic_torque = min(17.5, remaining * 0.25)
            self.torque_pct = max(15.0, min(45.0, base_torque + dynamic_torque))
        else:
            self.torque_pct = 0.0

    def _status_word(self) -> int:
        if not self._is_op():
            return 0x0000
        if self._is_drive_enabled():
            # Operation Enabled + Voltage Enabled + Quick Stop + Switched On + Ready
            status = 0x0237
            if abs(self.target_pos - self.actual_pos) <= 0.5:
                status |= 0x0400  # Bit 10: Target Reached
            return status
        # Ready to Switch On
        return 0x0231

    def _wkc(self) -> int:
        if self.al_state == 8:
            return 3
        if self.al_state == 4:
            return 2
        if self.al_state == 2:
            return 1
        return 0

    def _dc_jitter_ns(self) -> float:
        if self.al_state <= 1:
            return 0.0
        jitter = 120.0 + self.rng.uniform(-14.0, 14.0)
        return round(max(10.0, jitter), 1)

    def read_value(self, address: str):
        if address == "ecat.al_state":
            return int(self.al_state)
        if address == "ecat.wkc":
            return int(self._wkc())
        if address == "ecat.dc_jitter_ns":
            return self._dc_jitter_ns()
        if address == "sdo.0x6040.0":
            return int(self.control_word)
        if address == "sdo.0x6041.0":
            return int(self._status_word())
        if address == "sdo.0x607A.0":
            return round(self.target_pos, 3)
        if address == "sdo.0x6064.0":
            noise = self.rng.uniform(-0.015, 0.015) if self._is_drive_enabled() else 0.0
            return round(self.actual_pos + noise, 3)
        if address == "sdo.0x6077.0":
            if not self._is_drive_enabled():
                return 0.0
            val = max(15.0, min(45.0, self.torque_pct + self.rng.uniform(-0.25, 0.25)))
            return round(val, 2)
        if address == "pdo.do_clamp":
            return bool(self.do_clamp)
        if address == "pdo.di_ready":
            return bool(self._is_op())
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

    @staticmethod
    def _parse_int(value, label: str) -> int:
        if isinstance(value, bool):
            raise ValueError(f"invalid integer for {label}: {value!r}")
        if isinstance(value, int):
            return value
        if isinstance(value, float):
            if not math.isfinite(value) or value != math.floor(value):
                raise ValueError(f"invalid integer for {label}: {value!r}")
            return int(value)
        if isinstance(value, str):
            text = value.strip()
            try:
                return int(text, 0)
            except ValueError as exc:
                raise ValueError(f"invalid integer for {label}: {value!r}") from exc
        raise ValueError(f"invalid integer for {label}: {value!r}")

    @staticmethod
    def _parse_bool(value) -> bool:
        if isinstance(value, bool):
            return value
        if isinstance(value, int):
            return value != 0
        if isinstance(value, float):
            if not math.isfinite(value):
                raise ValueError(f"invalid boolean value: {value!r}")
            return value != 0
        if isinstance(value, str):
            token = value.strip().lower()
            if token in ("1", "true", "on", "yes"):
                return True
            if token in ("0", "false", "off", "no"):
                return False
        raise ValueError(f"invalid boolean value: {value!r}")

    def write(self, address: str, value) -> bool:
        self.step()
        if address == "ecat.al_state":
            state = self._parse_int(value, "ecat.al_state")
            if state not in VALID_AL_STATES:
                raise ValueError(f"unsupported AL state {state}; expected one of {VALID_AL_STATES}")
            self.al_state = state
            return True

        if address == "sdo.0x6040.0":
            cw = self._parse_int(value, "sdo.0x6040.0")
            if cw < 0 or cw > 0xFFFF:
                raise ValueError(f"control word out of uint16 range: {cw}")
            self.control_word = cw
            return True

        if address == "sdo.0x607A.0":
            if isinstance(value, bool):
                raise ValueError(f"invalid target position: {value!r}")
            try:
                pos = float(value)
            except (TypeError, ValueError) as exc:
                raise ValueError(f"invalid target position: {value!r}") from exc
            if not math.isfinite(pos):
                raise ValueError("target position must be finite")
            self.target_pos = max(-1000.0, min(1000.0, pos))
            return True

        if address == "pdo.do_clamp":
            self.do_clamp = self._parse_bool(value)
            return True

        if address in ALL_POINTS:
            raise ValueError(f"point {address} is read-only")
        raise ValueError(f"unknown point: {address}")


def configure_utf8_stdio() -> None:
    for stream in (sys.stdin, sys.stdout):
        reconfigure = getattr(stream, "reconfigure", None)
        if callable(reconfigure):
            reconfigure(encoding="utf-8")


def _reject_json_constant(token: str) -> None:
    raise ValueError(f"non-standard JSON constant not allowed: {token}")


def send(payload: dict) -> None:
    sys.stdout.write(json.dumps(payload, ensure_ascii=True, allow_nan=False) + "\n")
    sys.stdout.flush()


def main() -> int:
    configure_utf8_stdio()
    sim = EthercatSlaveSimulator()
    for raw_line in sys.stdin:
        line = raw_line.strip()
        if not line:
            continue
        try:
            req = json.loads(line, parse_constant=_reject_json_constant)
        except (json.JSONDecodeError, ValueError) as exc:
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

        is_notification = "id" not in req
        req_id = req.get("id")
        method = req.get("method", "")
        params = req.get("params") if isinstance(req.get("params"), dict) else {}

        def reply(payload: dict) -> None:
            if not is_notification:
                send(payload)

        if method == "hello":
            reply(
                {
                    "jsonrpc": "2.0",
                    "id": req_id,
                    "result": {
                        "protocolVersion": "1.0",
                        "pluginId": "demo.ethercat.slave",
                        "version": "1.0.0",
                        "capabilities": ["poll", "write"],
                    },
                }
            )
        elif method == "connect":
            reply({"jsonrpc": "2.0", "id": req_id, "result": {"connected": True}})
        elif method == "disconnect":
            reply({"jsonrpc": "2.0", "id": req_id, "result": {"disconnected": True}})
        elif method == "set_needs":
            count = sim.set_needs(params)
            reply({"jsonrpc": "2.0", "id": req_id, "result": {"ok": True, "count": count}})
        elif method in ("poll", "read"):
            samples = sim.poll(params)
            reply({"jsonrpc": "2.0", "id": req_id, "result": {"samples": samples}})
        elif method == "write":
            addr = str(params.get("address", "")).strip()
            try:
                sim.write(addr, params.get("value"))
            except ValueError as exc:
                reply(
                    {
                        "jsonrpc": "2.0",
                        "id": req_id,
                        "error": {"code": -32602, "message": str(exc)},
                    }
                )
            else:
                reply({"jsonrpc": "2.0", "id": req_id, "result": {"ok": True}})
        elif method == "ping":
            reply({"jsonrpc": "2.0", "id": req_id, "result": {"ok": True, "pong": True}})
        elif method == "shutdown":
            reply({"jsonrpc": "2.0", "id": req_id, "result": {"ok": True}})
            break
        else:
            reply(
                {
                    "jsonrpc": "2.0",
                    "id": req_id,
                    "error": {"code": -32601, "message": f"Method not found: {method}"},
                }
            )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
