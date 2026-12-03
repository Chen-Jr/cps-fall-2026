#!/usr/bin/env python3
"""
Edge Impulse Dual-Dataset Collector (Local Offline Web UI + USB Serial Logger)
==============================================================================
- Works 100% offline outdoors on Windows Laptop or Raspberry Pi (no internet needed).
- Connects to Arduino Nano 33 BLE Sense Rev2 over USB Serial (115200 baud).
- Collects two Edge Impulse CSV datasets simultaneously on a shared interval timer:
    * Dataset 1 (dataset_1_light/): APDS-9960 (RGBC/Lux) + AS7343 (14-Ch Spectral + Flicker Hz)
    * Dataset 2 (dataset_2_power/): INA260 (Solar V/I/P) + BQ25185 Rail V + HS3003 Temp/Hum
- Separate Start / Stop buttons for Set 1 and Set 2 (plus Start/Stop Both),
  sharing the same sample interval timer (default 5.0s) and auto-stopping at 1000 points.
- Editable filename input boxes so you can name files freely in the field
  (e.g., outdoor_sunny, overcast, indoor_fluorescent, night, etc.).

Usage:
    python edge_impulse_collector.py
"""

import csv
import json
import math
import os
import random
import re
import sys
import threading
import time
import webbrowser
from datetime import datetime
from http.server import BaseHTTPRequestHandler, HTTPServer
from urllib.parse import parse_qs, urlparse

# Automatically include bundled offline pyserial from ./vendor if present
BASE_DIR = os.path.dirname(os.path.abspath(__file__))
VENDOR_DIR = os.path.join(BASE_DIR, "vendor")
if os.path.isdir(VENDOR_DIR) and VENDOR_DIR not in sys.path:
    sys.path.insert(0, VENDOR_DIR)

try:
    import serial
    import serial.tools.list_ports
    HAS_PYSERIAL = True
except ImportError:
    HAS_PYSERIAL = False

# =============================================================================
# PATHS & CSV HEADERS
# =============================================================================
BASE_DIR = os.path.dirname(os.path.abspath(__file__))
DIR_SET1 = os.path.join(BASE_DIR, "dataset_1_light")
DIR_SET2 = os.path.join(BASE_DIR, "dataset_2_power")
os.makedirs(DIR_SET1, exist_ok=True)
os.makedirs(DIR_SET2, exist_ok=True)

CSV_HEADER_SET1 = [
    "timestamp",
    "apds_r", "apds_g", "apds_b", "apds_clear", "apds_lux",
    "f1_405nm", "f2_425nm", "fz_450nm", "f3_475nm", "f4_515nm", "f5_550nm",
    "fy_555nm", "fxl_600nm", "f6_640nm", "f7_690nm", "f8_745nm", "nir_855nm",
    "vis_clear_tl", "vis_clear_br",
    "spec_gain_x", "spec_sat", "flicker_hz"
]

CSV_HEADER_SET2 = [
    "timestamp",
    "panel_voltage_V", "panel_current_mA", "panel_power_mW",
    "bq_rail_voltage_V", "temp_C", "humidity_pct"
]

SPEC_CHANNELS = [
    "f1_405nm", "f2_425nm", "fz_450nm", "f3_475nm", "f4_515nm", "f5_550nm",
    "fy_555nm", "fxl_600nm", "f6_640nm", "f7_690nm", "f8_745nm", "nir_855nm",
    "vis_clear_tl", "vis_clear_br"
]


# =============================================================================
# COLLECTOR STATE ENGINE
# =============================================================================
class CollectorEngine:
    def __init__(self):
        self.lock = threading.Lock()
        self.ser = None
        self.port = ""
        self.connected = False
        self.demo_mode = False
        self.servo_mode = "HOLD"  # HOLD, DITHER, DETACH
        self.normalize_gain = True

        # Shared timer & target configuration
        self.interval_sec = 5.0
        self.max_points = 1000
        self.shared_tick_count = 0
        self.last_tick_time = 0.0

        # Latest sensor snapshot
        self.latest_data = {
            "ms": 0, "apds_ok": 0, "spec_ok": 0, "ina_ok": 0, "temp_ok": 0,
            "apds_r": 0, "apds_g": 0, "apds_b": 0, "apds_clear": 0, "apds_lux": 0.0,
            "f1_405nm": 0, "f2_425nm": 0, "fz_450nm": 0, "f3_475nm": 0,
            "f4_515nm": 0, "f5_550nm": 0, "fy_555nm": 0, "fxl_600nm": 0,
            "f6_640nm": 0, "f7_690nm": 0, "f8_745nm": 0, "nir_855nm": 0,
            "vis_clear_tl": 0, "vis_clear_br": 0,
            "spec_gain_x": 2.0, "spec_sat": 0, "flicker_hz": 0, "flicker_stat": 0,
            "panel_V": 0.0, "panel_mA": 0.0, "panel_mW": 0.0,
            "bq_rail_V": 0.0, "temp_C": 25.0, "hum_pct": 50.0, "servo_mode": 0
        }

        # Dataset 1 & Dataset 2 recording state
        self.set1 = {
            "active": False,
            "filename_input": "",
            "active_filepath": "",
            "count": 0,
            "file_handle": None,
            "csv_writer": None,
            "status_msg": "Standby - Ready"
        }
        self.set2 = {
            "active": False,
            "filename_input": "",
            "active_filepath": "",
            "count": 0,
            "file_handle": None,
            "csv_writer": None,
            "status_msg": "Standby - Ready"
        }

        self.logs = ["[SYS] Collector initialized. Select serial port or enable Demo Mode."]
        self.running = True

    def log(self, msg):
        ts = datetime.now().strftime("%H:%M:%S")
        line = f"[{ts}] {msg}"
        print(line)
        self.logs.append(line)
        if len(self.logs) > 60:
            self.logs.pop(0)

    def list_ports(self):
        if not HAS_PYSERIAL:
            return []
        ports = []
        for p in serial.tools.list_ports.comports():
            ports.append({"device": p.device, "desc": f"{p.device} - {p.description}"})
        return ports

    def connect_serial(self, port_name):
        with self.lock:
            self._close_serial_unlocked()
            if port_name == "DEMO":
                self.demo_mode = True
                self.connected = True
                self.port = "DEMO"
                self.log("Switched to Simulated DEMO Mode (for offline UI testing).")
                return True

            if not HAS_PYSERIAL:
                self.log("ERROR: pyserial not installed.")
                return False

            try:
                self.demo_mode = False
                self.ser = serial.Serial(port_name, 115200, timeout=0.2)
                self.port = port_name
                self.connected = True
                self.log(f"Connected to {port_name} at 115200 baud.")
                # Send current interval and servo mode to board
                self._send_cmd_unlocked(f"INTERVAL:{int(self.interval_sec * 1000)}")
                self._send_cmd_unlocked(f"SERVO:{self.servo_mode}")
                return True
            except Exception as e:
                self.log(f"ERROR connecting to {port_name}: {e}")
                self.connected = False
                return False

    def disconnect_serial(self):
        with self.lock:
            self._close_serial_unlocked()
            self.log("Disconnected serial port.")

    def _close_serial_unlocked(self):
        self.demo_mode = False
        self.connected = False
        if self.ser is not None:
            try:
                self.ser.close()
            except Exception:
                pass
            self.ser = None

    def _send_cmd_unlocked(self, cmd):
        if self.ser and self.ser.is_open:
            try:
                self.ser.write((cmd + "\n").encode("utf-8"))
            except Exception as e:
                self.log(f"Serial write error: {e}")

    def configure(self, interval_sec, max_points, servo_mode, normalize_gain):
        with self.lock:
            self.interval_sec = max(0.5, float(interval_sec))
            self.max_points = max(1, int(max_points))
            self.normalize_gain = bool(normalize_gain)
            if servo_mode in ("HOLD", "DITHER", "DETACH"):
                self.servo_mode = servo_mode
                self._send_cmd_unlocked(f"SERVO:{self.servo_mode}")
            self._send_cmd_unlocked(f"INTERVAL:{int(self.interval_sec * 1000)}")
            self.log(
                f"Config updated: interval={self.interval_sec}s, max_points={self.max_points}, "
                f"servo={self.servo_mode}, gain_norm={self.normalize_gain}"
            )

    @staticmethod
    def _sanitize_filename(raw_name, default_prefix, folder):
        clean = re.sub(r"[^A-Za-z0-9._-]+", "_", (raw_name or "").strip())
        clean = clean.strip("._-")
        if not clean:
            clean = f"{default_prefix}_{datetime.now().strftime('%Y%m%d_%H%M%S')}"
        if clean.lower().endswith(".csv"):
            clean = clean[:-4]

        candidate = os.path.join(folder, f"{clean}.csv")
        idx = 1
        while os.path.exists(candidate):
            candidate = os.path.join(folder, f"{clean}_{idx:03d}.csv")
            idx += 1
        return candidate

    def start_set(self, set_num, custom_name, sync_reset=False):
        with self.lock:
            target = self.set1 if set_num == 1 else self.set2
            folder = DIR_SET1 if set_num == 1 else DIR_SET2
            header = CSV_HEADER_SET1 if set_num == 1 else CSV_HEADER_SET2
            default_prefix = "light_sample" if set_num == 1 else "power_sample"

            if target["active"]:
                self._stop_set_unlocked(set_num, "Restarted")

            filepath = self._sanitize_filename(custom_name, default_prefix, folder)
            f = open(filepath, mode="w", newline="", encoding="utf-8")
            writer = csv.writer(f)
            writer.writerow(header)
            f.flush()

            target["active"] = True
            target["filename_input"] = custom_name
            target["active_filepath"] = filepath
            target["count"] = 0
            target["file_handle"] = f
            target["csv_writer"] = writer
            target["status_msg"] = f"Recording -> {os.path.basename(filepath)}"

            if sync_reset or not (self.set1["active"] and self.set2["active"]):
                self.shared_tick_count = 0
                self.last_tick_time = 0.0  # Trigger immediate first point

            self.log(f"Started Set {set_num}: {filepath} (Target: {self.max_points} pts @ {self.interval_sec}s)")

    def stop_set(self, set_num, reason="Stopped by user"):
        with self.lock:
            self._stop_set_unlocked(set_num, reason)

    def _stop_set_unlocked(self, set_num, reason="Stopped"):
        target = self.set1 if set_num == 1 else self.set2
        if target["file_handle"] is not None:
            try:
                target["file_handle"].flush()
                target["file_handle"].close()
            except Exception:
                pass
            target["file_handle"] = None
            target["csv_writer"] = None

        was_active = target["active"]
        target["active"] = False
        saved_name = os.path.basename(target["active_filepath"]) if target["active_filepath"] else "none"
        target["status_msg"] = f"{reason} ({target['count']} pts saved in {saved_name})"
        if was_active:
            self.log(f"Set {set_num} stopped ({reason}): {target['count']} points -> {target['active_filepath']}")

    def _generate_demo_sample(self):
        t = time.time()
        sun_wave = 0.65 + 0.35 * math.sin(t * 0.1)
        gain_x = 2.0
        self.latest_data = {
            "ms": int((t * 1000) % 100000000),
            "apds_ok": 1, "spec_ok": 1, "ina_ok": 1, "temp_ok": 1,
            "apds_r": int(1800 * sun_wave + random.randint(-20, 20)),
            "apds_g": int(2100 * sun_wave + random.randint(-20, 20)),
            "apds_b": int(1950 * sun_wave + random.randint(-20, 20)),
            "apds_clear": int(5200 * sun_wave + random.randint(-40, 40)),
            "apds_lux": round(6500.0 * sun_wave + random.uniform(-30, 30), 2),
            "f1_405nm": int(1200 * sun_wave),
            "f2_425nm": int(1650 * sun_wave),
            "fz_450nm": int(2400 * sun_wave),
            "f3_475nm": int(2900 * sun_wave),
            "f4_515nm": int(3400 * sun_wave),
            "f5_550nm": int(3800 * sun_wave),
            "fy_555nm": int(3900 * sun_wave),
            "fxl_600nm": int(3600 * sun_wave),
            "f6_640nm": int(3100 * sun_wave),
            "f7_690nm": int(2500 * sun_wave),
            "f8_745nm": int(1900 * sun_wave),
            "nir_855nm": int(1450 * sun_wave),
            "vis_clear_tl": int(8200 * sun_wave),
            "vis_clear_br": int(8150 * sun_wave),
            "spec_gain_x": gain_x,
            "spec_sat": 0,
            "flicker_hz": 0,
            "flicker_stat": 32,
            "panel_V": round(4.85 + 0.35 * sun_wave + random.uniform(-0.02, 0.02), 4),
            "panel_mA": round(180.0 * sun_wave + random.uniform(-3.0, 3.0), 2),
            "panel_mW": round((4.85 + 0.35 * sun_wave) * (180.0 * sun_wave), 2),
            "bq_rail_V": round(4.98 if sun_wave > 0.45 else 4.35, 3),
            "temp_C": round(24.5 + 2.0 * sun_wave, 2),
            "hum_pct": round(46.0 - 3.0 * sun_wave, 1),
            "servo_mode": 0 if self.servo_mode == "HOLD" else (1 if self.servo_mode == "DITHER" else 2)
        }

    def _record_tick_unlocked(self):
        d = self.latest_data
        interval_ms = int(round(self.interval_sec * 1000))

        # Record Set 1 row if active
        if self.set1["active"] and self.set1["csv_writer"] is not None:
            ts_ms = self.set1["count"] * interval_ms
            gain_x = max(0.5, float(d.get("spec_gain_x", 1.0)))
            spec_vals = []
            for ch in SPEC_CHANNELS:
                raw_val = float(d.get(ch, 0))
                val = round(raw_val / gain_x, 2) if self.normalize_gain else int(raw_val)
                spec_vals.append(val)

            row1 = [
                ts_ms,
                d.get("apds_r", 0),
                d.get("apds_g", 0),
                d.get("apds_b", 0),
                d.get("apds_clear", 0),
                d.get("apds_lux", 0.0),
                *spec_vals,
                gain_x,
                d.get("spec_sat", 0),
                d.get("flicker_hz", 0)
            ]
            self.set1["csv_writer"].writerow(row1)
            self.set1["file_handle"].flush()
            self.set1["count"] += 1

            if self.set1["count"] >= self.max_points:
                self._stop_set_unlocked(1, f"Auto-Stopped at {self.max_points} pts")

        # Record Set 2 row if active
        if self.set2["active"] and self.set2["csv_writer"] is not None:
            ts_ms = self.set2["count"] * interval_ms
            row2 = [
                ts_ms,
                d.get("panel_V", 0.0),
                d.get("panel_mA", 0.0),
                d.get("panel_mW", 0.0),
                d.get("bq_rail_V", 0.0),
                d.get("temp_C", 0.0),
                d.get("hum_pct", 0.0)
            ]
            self.set2["csv_writer"].writerow(row2)
            self.set2["file_handle"].flush()
            self.set2["count"] += 1

            if self.set2["count"] >= self.max_points:
                self._stop_set_unlocked(2, f"Auto-Stopped at {self.max_points} pts")

        if self.set1["active"] or self.set2["active"]:
            self.shared_tick_count += 1

    def worker_loop(self):
        while self.running:
            now = time.time()
            with self.lock:
                # 1. Read incoming serial lines if connected to hardware
                if self.connected and not self.demo_mode and self.ser is not None:
                    try:
                        while self.ser.in_waiting > 0:
                            raw = self.ser.readline().decode("utf-8", errors="ignore").strip()
                            if raw.startswith("DATA:"):
                                payload = json.loads(raw[5:])
                                self.latest_data.update(payload)
                            elif raw.startswith("INFO:"):
                                self.log(f"[MCU] {raw[5:]}")
                    except Exception as e:
                        self.log(f"Serial read error: {e}")
                        self._close_serial_unlocked()

                # 2. Check shared interval timer
                if now - self.last_tick_time >= self.interval_sec:
                    self.last_tick_time = now
                    if self.demo_mode:
                        self._generate_demo_sample()
                    elif self.connected and self.ser is not None:
                        self._send_cmd_unlocked("SAMPLE_NOW")

                    if self.connected and (self.set1["active"] or self.set2["active"]):
                        self._record_tick_unlocked()

            time.sleep(0.05)

    def get_status_dict(self):
        with self.lock:
            return {
                "connected": self.connected,
                "port": self.port,
                "demo_mode": self.demo_mode,
                "ports": self.list_ports(),
                "interval_sec": self.interval_sec,
                "max_points": self.max_points,
                "servo_mode": self.servo_mode,
                "normalize_gain": self.normalize_gain,
                "shared_tick_count": self.shared_tick_count,
                "latest": self.latest_data,
                "set1": {
                    "active": self.set1["active"],
                    "count": self.set1["count"],
                    "filepath": os.path.basename(self.set1["active_filepath"]) if self.set1["active_filepath"] else "",
                    "status_msg": self.set1["status_msg"]
                },
                "set2": {
                    "active": self.set2["active"],
                    "count": self.set2["count"],
                    "filepath": os.path.basename(self.set2["active_filepath"]) if self.set2["active_filepath"] else "",
                    "status_msg": self.set2["status_msg"]
                },
                "logs": self.logs[-18:]
            }


ENGINE = CollectorEngine()

# =============================================================================
# EMBEDDED OFFLINE WEB UI (100% Self-Contained HTML/CSS/JS, No Internet Needed)
# =============================================================================
HTML_PAGE = """<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width, initial-scale=1.0">
<title>Edge Impulse Dual Data Collector - Project 769</title>
<style>
  :root {
    --bg: #0f172a; --card: #1e293b; --border: #334155;
    --text: #f8fafc; --muted: #94a3b8;
    --green: #10b981; --red: #ef4444; --blue: #3b82f6; --amber: #f59e0b;
  }
  * { box-sizing: border-box; font-family: system-ui, -apple-system, sans-serif; }
  body { margin: 0; padding: 16px; background: var(--bg); color: var(--text); }
  h1 { margin: 0 0 6px 0; font-size: 1.35rem; }
  .sub { color: var(--muted); font-size: 0.9rem; margin-bottom: 14px; }
  .grid { display: grid; grid-template-columns: repeat(auto-fit, minmax(340px, 1fr)); gap: 14px; margin-bottom: 14px; }
  .card { background: var(--card); border: 1px solid var(--border); border-radius: 10px; padding: 14px; }
  .card h2 { margin: 0 0 10px 0; font-size: 1.05rem; display: flex; justify-content: space-between; align-items: center; }
  label { display: block; font-size: 0.82rem; color: var(--muted); margin-bottom: 4px; }
  input[type="text"], input[type="number"], select {
    width: 100%; padding: 9px 10px; border-radius: 6px; border: 1px solid var(--border);
    background: #0b1120; color: var(--text); font-size: 0.95rem; margin-bottom: 10px;
  }
  .row { display: flex; gap: 10px; align-items: center; flex-wrap: wrap; }
  .row > * { flex: 1; }
  button {
    padding: 10px 14px; border: none; border-radius: 6px; font-weight: 600;
    font-size: 0.92rem; cursor: pointer; color: #fff; transition: opacity 0.15s;
  }
  button:hover { opacity: 0.9; }
  button:disabled { opacity: 0.4; cursor: not-allowed; }
  .btn-start { background: var(--green); }
  .btn-stop { background: var(--red); }
  .btn-blue { background: var(--blue); }
  .btn-amber { background: var(--amber); color: #111; }
  .badge { padding: 3px 8px; border-radius: 999px; font-size: 0.78rem; font-weight: 700; }
  .badge-on { background: rgba(16,185,129,0.2); color: #34d399; border: 1px solid #059669; }
  .badge-off { background: rgba(239,68,68,0.18); color: #f87171; border: 1px solid #b91c1c; }
  .prog-wrap { background: #0b1120; border-radius: 8px; height: 22px; overflow: hidden; margin: 8px 0; border: 1px solid var(--border); }
  .prog-bar { background: linear-gradient(90deg, #10b981, #3b82f6); height: 100%; width: 0%; transition: width 0.25s; }
  .kv-grid { display: grid; grid-template-columns: repeat(auto-fill, minmax(115px, 1fr)); gap: 8px; margin-top: 10px; }
  .kv { background: #0b1120; padding: 7px 9px; border-radius: 6px; border: 1px solid #1e293b; }
  .kv .k { font-size: 0.72rem; color: var(--muted); }
  .kv .v { font-size: 1.0rem; font-weight: 700; margin-top: 2px; font-family: monospace; }
  .logbox { background: #070b14; border: 1px solid var(--border); border-radius: 8px; padding: 10px; font-family: monospace; font-size: 0.82rem; height: 140px; overflow-y: auto; color: #cbd5e1; }
</style>
</head>
<body>

<h1>☀️ Edge Impulse Dual Dataset Collector (Project 769)</h1>
<div class="sub">Offline Local Web Interface • Shared Timer & Counter • Independent Start/Stop for Set 1 (Light) & Set 2 (Power)</div>

<!-- CONNECTION & SHARED TIMER CONFIG -->
<div class="grid">
  <div class="card">
    <h2>1. USB Serial Connection <span id="connBadge" class="badge badge-off">DISCONNECTED</span></h2>
    <div class="row">
      <div style="flex:2">
        <label>Serial Port (or Offline Demo Simulator)</label>
        <select id="portSelect"><option value="DEMO">DEMO - Simulated Sensors (Test UI)</option></select>
      </div>
      <div style="flex:1; padding-top:10px;">
        <button class="btn-blue" style="width:100%" onclick="connectPort()">Connect</button>
      </div>
    </div>
    <div class="row" style="margin-top:4px;">
      <button style="background:#475569" onclick="refreshPorts()">🔄 Refresh Ports</button>
      <button style="background:#475569" onclick="apiCall('/api/sample_now')">⚡ Sample Now</button>
    </div>
  </div>

  <div class="card">
    <h2>2. Shared Counter & Interval Settings <span id="tickBadge" class="badge badge-on">Tick #0</span></h2>
    <div class="row">
      <div>
        <label>Sample Interval (sec)</label>
        <input type="number" id="intervalInput" value="5.0" min="0.5" step="0.5">
      </div>
      <div>
        <label>Auto-Stop Points</label>
        <input type="number" id="maxPointsInput" value="1000" min="1" step="50">
      </div>
      <div>
        <label>2× Servo Load (Set 2)</label>
        <select id="servoModeSelect">
          <option value="HOLD">HOLD (PWM On)</option>
          <option value="DITHER">DITHER (±3° Step)</option>
          <option value="DETACH">DETACH (PWM Off)</option>
        </select>
      </div>
    </div>
    <div class="row">
      <label style="display:flex;align-items:center;gap:6px;cursor:pointer;margin:0;">
        <input type="checkbox" id="normGainCheck" checked> Gain-Normalize AS7343 Channels (raw / gain_x)
      </label>
      <button class="btn-amber" onclick="applyConfig()">Apply Settings</button>
    </div>
  </div>
</div>

<!-- MASTER SYNC START/STOP BOTH BAR -->
<div class="card" style="margin-bottom:14px;">
  <div class="row">
    <div style="flex:2">
      <strong>Simultaneous Collection Control (Shared Counter):</strong>
      <div style="font-size:0.83rem;color:var(--muted);">Starts or stops both CSV loggers together on the exact same 5s tick, or use the individual buttons below.</div>
    </div>
    <button class="btn-start" onclick="startBoth()">▶▶ START BOTH (Set 1 + Set 2)</button>
    <button class="btn-stop" onclick="stopBoth()">■■ STOP BOTH</button>
  </div>
</div>

<!-- DATASET 1 & DATASET 2 CARDS -->
<div class="grid">
  <!-- SET 1: LIGHT -->
  <div class="card">
    <h2>Dataset 1: Light (APDS-9960 + AS7343 + Flicker) <span id="set1Badge" class="badge badge-off">IDLE</span></h2>
    <label>CSV Filename / Weather Label (saves to <code>dataset_1_light/</code> — edit freely):</label>
    <input type="text" id="set1Name" placeholder="e.g. outdoor_sunny.light or indoor_led or overcast">
    <div class="row">
      <button id="btnStart1" class="btn-start" onclick="startSet(1)">▶ Start Set 1 (Light)</button>
      <button id="btnStop1" class="btn-stop" onclick="stopSet(1)" disabled>■ Stop Set 1</button>
    </div>
    <div class="prog-wrap"><div id="prog1" class="prog-bar"></div></div>
    <div style="display:flex;justify-content:space-between;font-size:0.84rem;">
      <span id="set1Status" style="color:var(--muted)">Standby</span>
      <strong id="set1Count">0 / 1000 pts</strong>
    </div>

    <div class="kv-grid">
      <div class="kv"><div class="k">APDS Lux</div><div class="v" id="v_lux">--</div></div>
      <div class="kv"><div class="k">APDS R/G/B/C</div><div class="v" id="v_rgbc" style="font-size:0.82rem">--</div></div>
      <div class="kv"><div class="k">Flicker Hz</div><div class="v" id="v_flicker" style="color:#38bdf8">-- Hz</div></div>
      <div class="kv"><div class="k">AS7343 Gain</div><div class="v" id="v_gain">--x</div></div>
      <div class="kv"><div class="k">F1 (405nm UV)</div><div class="v" id="v_f1">--</div></div>
      <div class="kv"><div class="k">FZ (450nm Blue)</div><div class="v" id="v_fz">--</div></div>
      <div class="kv"><div class="k">F4 (515nm Grn)</div><div class="v" id="v_f4">--</div></div>
      <div class="kv"><div class="k">FY (555nm Yel)</div><div class="v" id="v_fy">--</div></div>
      <div class="kv"><div class="k">FXL (600nm Org)</div><div class="v" id="v_fxl">--</div></div>
      <div class="kv"><div class="k">F6 (640nm Red)</div><div class="v" id="v_f6">--</div></div>
      <div class="kv"><div class="k">F8 (745nm Deep)</div><div class="v" id="v_f8">--</div></div>
      <div class="kv"><div class="k">NIR (855nm IR)</div><div class="v" id="v_nir">--</div></div>
    </div>
  </div>

  <!-- SET 2: POWER -->
  <div class="card">
    <h2>Dataset 2: Power (INA260 + BQ25185 + HS3003) <span id="set2Badge" class="badge badge-off">IDLE</span></h2>
    <label>CSV Filename / Weather Label (saves to <code>dataset_2_power/</code> — edit freely):</label>
    <input type="text" id="set2Name" placeholder="e.g. outdoor_sunny.power or cloudy_servo_load">
    <div class="row">
      <button id="btnStart2" class="btn-start" onclick="startSet(2)">▶ Start Set 2 (Power)</button>
      <button id="btnStop2" class="btn-stop" onclick="stopSet(2)" disabled>■ Stop Set 2</button>
    </div>
    <div class="prog-wrap"><div id="prog2" class="prog-bar"></div></div>
    <div style="display:flex;justify-content:space-between;font-size:0.84rem;">
      <span id="set2Status" style="color:var(--muted)">Standby</span>
      <strong id="set2Count">0 / 1000 pts</strong>
    </div>

    <div class="kv-grid">
      <div class="kv"><div class="k">Solar Panel V</div><div class="v" id="v_pv" style="color:#fbbf24">-- V</div></div>
      <div class="kv"><div class="k">Solar Current</div><div class="v" id="v_pi" style="color:#34d399">-- mA</div></div>
      <div class="kv"><div class="k">Solar Power</div><div class="v" id="v_pp" style="color:#60a5fa">-- mW</div></div>
      <div class="kv"><div class="k">BQ25185 Rail V</div><div class="v" id="v_bqv">-- V</div></div>
      <div class="kv"><div class="k">Temp (HS3003)</div><div class="v" id="v_temp">-- °C</div></div>
      <div class="kv"><div class="k">Humidity</div><div class="v" id="v_hum">-- %</div></div>
    </div>
  </div>
</div>

<!-- SYSTEM LOG -->
<div class="card">
  <h2>Event & CSV Save Log</h2>
  <div id="logBox" class="logbox"></div>
</div>

<script>
let portsLoaded = false;

async function apiCall(url) {
  const res = await fetch(url);
  return await res.json();
}

async function refreshPorts() {
  const st = await apiCall('/api/status');
  const sel = document.getElementById('portSelect');
  const prev = sel.value;
  sel.innerHTML = '';
  st.ports.forEach(p => {
    const opt = document.createElement('option');
    opt.value = p.device;
    opt.textContent = p.desc;
    sel.appendChild(opt);
  });
  const demoOpt = document.createElement('option');
  demoOpt.value = 'DEMO';
  demoOpt.textContent = 'DEMO - Simulated Sensors (Offline Test)';
  sel.appendChild(demoOpt);
  if (prev) sel.value = prev;
}

async function connectPort() {
  const port = document.getElementById('portSelect').value;
  await apiCall('/api/connect?port=' + encodeURIComponent(port));
}

async function applyConfig() {
  const iv = document.getElementById('intervalInput').value;
  const mp = document.getElementById('maxPointsInput').value;
  const sm = document.getElementById('servoModeSelect').value;
  const ng = document.getElementById('normGainCheck').checked ? '1' : '0';
  await apiCall(`/api/config?interval=${iv}&max_points=${mp}&servo=${sm}&norm=${ng}`);
}

async function startSet(n) {
  await applyConfig();
  const name = document.getElementById('set' + n + 'Name').value;
  await apiCall(`/api/start?set=${n}&name=${encodeURIComponent(name)}`);
}

async function stopSet(n) {
  await apiCall(`/api/stop?set=${n}`);
}

async function startBoth() {
  await applyConfig();
  const n1 = document.getElementById('set1Name').value;
  const n2 = document.getElementById('set2Name').value;
  await apiCall(`/api/start_both?name1=${encodeURIComponent(n1)}&name2=${encodeURIComponent(n2)}`);
}

async function stopBoth() {
  await apiCall('/api/stop_both');
}

async function pollStatus() {
  try {
    const st = await apiCall('/api/status');
    if (!portsLoaded) {
      portsLoaded = true;
      await refreshPorts();
    }

    const cb = document.getElementById('connBadge');
    if (st.connected) {
      cb.textContent = st.demo_mode ? 'DEMO MODE' : ('CONNECTED: ' + st.port);
      cb.className = 'badge badge-on';
    } else {
      cb.textContent = 'DISCONNECTED';
      cb.className = 'badge badge-off';
    }

    document.getElementById('tickBadge').textContent = 'Shared Counter: ' + st.shared_tick_count;

    // Update Set 1 UI
    const b1 = document.getElementById('set1Badge');
    b1.textContent = st.set1.active ? 'RECORDING' : 'IDLE';
    b1.className = st.set1.active ? 'badge badge-on' : 'badge badge-off';
    document.getElementById('btnStart1').disabled = st.set1.active;
    document.getElementById('btnStop1').disabled = !st.set1.active;
    document.getElementById('set1Status').textContent = st.set1.status_msg;
    document.getElementById('set1Count').textContent = `${st.set1.count} / ${st.max_points} pts`;
    document.getElementById('prog1').style.width = Math.min(100, (st.set1.count / st.max_points) * 100) + '%';

    // Update Set 2 UI
    const b2 = document.getElementById('set2Badge');
    b2.textContent = st.set2.active ? 'RECORDING' : 'IDLE';
    b2.className = st.set2.active ? 'badge badge-on' : 'badge badge-off';
    document.getElementById('btnStart2').disabled = st.set2.active;
    document.getElementById('btnStop2').disabled = !st.set2.active;
    document.getElementById('set2Status').textContent = st.set2.status_msg;
    document.getElementById('set2Count').textContent = `${st.set2.count} / ${st.max_points} pts`;
    document.getElementById('prog2').style.width = Math.min(100, (st.set2.count / st.max_points) * 100) + '%';

    // Live sensor telemetry
    const d = st.latest;
    document.getElementById('v_lux').textContent = d.apds_lux;
    document.getElementById('v_rgbc').textContent = `${d.apds_r}/${d.apds_g}/${d.apds_b}/${d.apds_clear}`;
    document.getElementById('v_flicker').textContent = d.flicker_hz + ' Hz';
    document.getElementById('v_gain').textContent = d.spec_gain_x + 'x';
    document.getElementById('v_f1').textContent = d.f1_405nm;
    document.getElementById('v_fz').textContent = d.fz_450nm;
    document.getElementById('v_f4').textContent = d.f4_515nm;
    document.getElementById('v_fy').textContent = d.fy_555nm;
    document.getElementById('v_fxl').textContent = d.fxl_600nm;
    document.getElementById('v_f6').textContent = d.f6_640nm;
    document.getElementById('v_f8').textContent = d.f8_745nm;
    document.getElementById('v_nir').textContent = d.nir_855nm;

    document.getElementById('v_pv').textContent = Number(d.panel_V).toFixed(3) + ' V';
    document.getElementById('v_pi').textContent = Number(d.panel_mA).toFixed(1) + ' mA';
    document.getElementById('v_pp').textContent = Number(d.panel_mW).toFixed(1) + ' mW';
    document.getElementById('v_bqv').textContent = Number(d.bq_rail_V).toFixed(2) + ' V';
    document.getElementById('v_temp').textContent = Number(d.temp_C).toFixed(1) + ' °C';
    document.getElementById('v_hum').textContent = Number(d.hum_pct).toFixed(1) + ' %';

    document.getElementById('logBox').innerHTML = st.logs.join('<br>');
  } catch (e) {}
}

setInterval(pollStatus, 500);
pollStatus();
</script>
</body>
</html>
"""


class RequestHandler(BaseHTTPRequestHandler):
    def log_message(self, format, *args):
        pass  # Keep console clean for sensor logs

    def _send_json(self, obj):
        body = json.dumps(obj).encode("utf-8")
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        parsed = urlparse(self.path)
        qs = parse_qs(parsed.query)

        if parsed.path == "/":
            body = HTML_PAGE.encode("utf-8")
            self.send_response(200)
            self.send_header("Content-Type", "text/html; charset=utf-8")
            self.end_headers()
            self.wfile.write(body)
            return

        if parsed.path == "/api/status":
            self._send_json(ENGINE.get_status_dict())
            return

        if parsed.path == "/api/connect":
            port = qs.get("port", ["DEMO"])[0]
            ENGINE.connect_serial(port)
            self._send_json({"ok": True})
            return

        if parsed.path == "/api/config":
            iv = float(qs.get("interval", [5.0])[0])
            mp = int(qs.get("max_points", [1000])[0])
            sm = qs.get("servo", ["HOLD"])[0]
            ng = qs.get("norm", ["1"])[0] == "1"
            ENGINE.configure(iv, mp, sm, ng)
            self._send_json({"ok": True})
            return

        if parsed.path == "/api/start":
            s = int(qs.get("set", [1])[0])
            name = qs.get("name", [""])[0]
            ENGINE.start_set(s, name, sync_reset=False)
            self._send_json({"ok": True})
            return

        if parsed.path == "/api/stop":
            s = int(qs.get("set", [1])[0])
            ENGINE.stop_set(s)
            self._send_json({"ok": True})
            return

        if parsed.path == "/api/start_both":
            n1 = qs.get("name1", [""])[0]
            n2 = qs.get("name2", [""])[0]
            ENGINE.start_set(1, n1, sync_reset=True)
            ENGINE.start_set(2, n2, sync_reset=True)
            self._send_json({"ok": True})
            return

        if parsed.path == "/api/stop_both":
            ENGINE.stop_set(1)
            ENGINE.stop_set(2)
            self._send_json({"ok": True})
            return

        if parsed.path == "/api/sample_now":
            with ENGINE.lock:
                if ENGINE.demo_mode:
                    ENGINE._generate_demo_sample()
                else:
                    ENGINE._send_cmd_unlocked("SAMPLE_NOW")
            self._send_json({"ok": True})
            return

        self.send_response(404)
        self.end_headers()


def main():
    # Auto-connect if an Arduino COM port is already plugged in
    ports = ENGINE.list_ports()
    for p in ports:
        if "Arduino" in p["desc"] or "Nano" in p["desc"] or "USB Serial" in p["desc"]:
            ENGINE.connect_serial(p["device"])
            break

    worker = threading.Thread(target=ENGINE.worker_loop, daemon=True)
    worker.start()

    # Try friendly candidate ports first; fall back to 0 (OS picks any guaranteed free port)
    server = None
    for candidate_port in (8080, 8769, 8090, 5050, 0):
        try:
            server = HTTPServer(("127.0.0.1", candidate_port), RequestHandler)
            break
        except OSError:
            continue

    if server is None:
        server = HTTPServer(("127.0.0.1", 0), RequestHandler)

    port_num = server.server_address[1]
    url = f"http://127.0.0.1:{port_num}"

    print("==================================================================")
    print("  Edge Impulse Dual-Dataset Collector Running!")
    print(f"  Local Offline Web UI : {url}")
    print(f"  Set 1 Light CSV Dir  : {DIR_SET1}")
    print(f"  Set 2 Power CSV Dir  : {DIR_SET2}")
    print("  Press Ctrl+C to stop server.")
    print("==================================================================")

    try:
        webbrowser.open(url)
    except Exception:
        pass

    try:
        server.serve_forever()
    except KeyboardInterrupt:
        print("\nShutting down collector and closing open CSV files...")
        ENGINE.running = False
        ENGINE.stop_set(1, "Server exit")
        ENGINE.stop_set(2, "Server exit")
        ENGINE.disconnect_serial()


if __name__ == "__main__":
    main()

