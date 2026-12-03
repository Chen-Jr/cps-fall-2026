# Raspberry Pi (Zero 2 W / Pi 4 / Pi 5) — Arduino Nano 33 BLE Sense Gateway & WebRTC Camera Server

This repository contains the host communication and WebRTC camera streaming service running on a **Raspberry Pi (Zero 2 W, Pi 4, or Pi 5)**, interfacing with an **Arduino Nano 33 BLE Sense Rev2** running the Dual-Axis Autonomous Solar Tracker firmware (`Project 769/SolarTracker`) and streaming both live camera video and sensor telemetry to a local PC Web Interface.

The architecture follows the proven pattern established in `PiCamera` / `EnvMonitor`, featuring asynchronous BLE management via `bleak`, automatic auto-reconnect, bidirectional commands, RTC clock synchronization, real-time telemetry decoding, multi-camera `Picamera2` WebRTC streaming (`aiortc`), parallel WebSocket/REST data endpoints, and mock fallback.

---

## System Architecture

```
+-------------------------------------+       BLE GATT        +----------------------------------------+
|  Arduino Nano 33 BLE Sense Rev2     | <-------------------> |  Raspberry Pi (Zero 2 W / Pi 4 / Pi 5) |
|  (Peripheral / GATT Server)         |                       |  (Central / GATT Client + WebRTC Host) |
|                                     |  1. Telemetry (10Hz)  |                                        |
|  - BLEComm.cpp ("SolarTracker-MCU") | --------------------> |  - solar_tracker.ble_relay             |
|  - Filtered Lux, Temp, INA260, Batt |  2. Spectrum (0.5Hz)  |  - solar_tracker.telemetry_logger      |
|  - AS7343 14-Ch + Flicker Hz        | --------------------> |  - solar_tracker.camera (Picamera2)    |
|  - Dual Servos (MG90S)              |  3. Commands (Write)  |  - solar_tracker.webrtc / signaling    |
|  - DS3231/DS1302 RTC Clock          | <-------------------- |  - cli.py (Interactive Console)        |
|  - Raw -> ML | Filtered -> Pi BLE   |  4. RTC Sync (Write)  |  - main.py (Daemon Service)            |
+-------------------------------------+ <-------------------- +----------------------------------------+
                                                                                  |
                                            Local Wi-Fi / LAN (Port 8080)         |
                                       +------------------------------------------+
                                       |  1. WebRTC VideoTrack (1280x720 @ 30fps)
                                       |  2. WebRTC DataChannels ('telemetry', 'spectrum', 'control')
                                       |  3. WebSocket ('ws://<pi-ip>:8080/ws') for JSON stream & commands
                                       |  4. REST API ('/api/status', '/api/capture', '/api/logs/*')
                                       v
                        +-------------------------------------+
                        |  Local PC Web Interface             |
                        |  - Live Camera Stream & Controls    |
                        |  - Live 33BLE Telemetry & Spectrum  |
                        |  - Save CSVs & 4K JPEG Stills on PC |
                        +-------------------------------------+
```

---

## Supported Raspberry Pi Boards & Cameras

### 1. Supported Raspberry Pi Boards
Automatically detected via `/proc/device-tree/model` and `/proc/meminfo` in [`solar_tracker/camera.py`](file:///d:/Program/GA%20program/Project%20769/Pi%20camera/solar_tracker/camera.py):
- **Raspberry Pi Zero 2 W** (512 MB RAM — uses 2 DMA buffers, `1280x720 @ 30fps` stream with `640x480` fallback)
- **Raspberry Pi 4 Model B** (1 GB – 8 GB RAM — uses 4 DMA buffers)
- **Raspberry Pi 5** (2 GB – 16 GB RAM — uses 4 DMA buffers)

### 2. Supported Cameras (`Picamera2` / `libcamera` + USB V4L2 Fallback)
Automatically detected via `Picamera2().camera_properties` and `camera_controls`:

| Camera Version | Sensor | Max Still Resolution | Autofocus (`AfMode`) | Notes |
|---|---|---|---|---|
| **Camera Module 3** (Std / Wide / NoIR) | Sony **IMX708** (12 MP) | `4608 x 2592` | **Yes** (Continuous / Manual / Single PDAF) | Full AF & LensPosition support |
| **HQ Camera** (C / CS / M12) | Sony **IMX477** (12.3 MP) | `4056 x 3040` | Manual lens (auto-skips `AfMode`) | Clamps 4K stills to `4056x3040` |
| **Camera Module v2** (Std / NoIR) | Sony **IMX219** (8 MP) | `3280 x 2464` | Fixed focus (auto-skips `AfMode`) | Clamps stills to `3280x2464` |
| **Camera Module v1** | OmniVision **OV5647** (5 MP) | `2592 x 1944` | Fixed focus (auto-skips `AfMode`) | Clamps stills to `2592x1944` |
| **Global Shutter Camera** | Sony **IMX296** (1.58 MP) | `1456 x 1088` | Manual lens (auto-skips `AfMode`) | Clamps stills to `1456x1088` |
| **USB Webcam** (Fallback) | V4L2 / UVC | `1920 x 1080` | Hardware dependent | Automatic fallback if no CSI camera |

---

## GATT Service & Characteristics

| Parameter | UUID / Value | Properties | Description |
|---|---|---|---|
| **Device Name** | `SolarTracker-MCU` | Advertised | Broadcast local name visible during BLE scans |
| **Service** | `19B10000-E8F2-537E-4F6C-D104768A1214` | Primary Service | Master Solar Tracker GATT Service |
| **Telemetry** | `19B10001-E8F2-537E-4F6C-D104768A1214` | Read, Notify | 79-byte packed binary struct (`<I9fBI3fBB5f`, filtered sensor values + 5 Edge Impulse ML outputs) |
| **Control** | `19B10002-E8F2-537E-4F6C-D104768A1214` | Write | Variable-length command packet (`[CmdId, Params...]`) |
| **TimeSync** | `19B10003-E8F2-537E-4F6C-D104768A1214` | Write | 7-byte RTC timestamp `[YYYY_hi, YYYY_lo, MM, DD, hh, mm, ss]` |
| **Spectrum** | `19B10004-E8F2-537E-4F6C-D104768A1214` | Read, Notify | 32-byte packed AS7343 14-channel spectral frame + flicker Hz (`<14HBBH`) |

---

## Binary Packet Layouts

### 1. Telemetry Packet (`BLETelemetryPacket`, Rev 3 — 79 bytes, backwards-compatible with 58B Rev 2 & 45B Rev 1)
Packed as little-endian `<I9fBI3fBB5f`:
1. `timestampMs` (`uint32`, 4B): Milliseconds since MCU boot.
2. `currentPanDeg` (`float`, 4B): Current smoothed servo pan angle (0–180°).
3. `currentTiltDeg` (`float`, 4B): Current smoothed servo tilt angle (0–180°).
4. `sunAzimuthDeg` (`float`, 4B): Calculated solar azimuth angle.
5. `sunElevationDeg` (`float`, 4B): Calculated solar elevation angle.
6. `imuPitchDeg` (`float`, 4B): Panel physical elevation attitude.
7. `imuRollDeg` (`float`, 4B): Panel cross-axis tilt.
8. `panelTempC` (`float`, 4B): Filtered HTS221/HS3003 panel surface temperature (°C).
9. `ambientLux` (`float`, 4B): Filtered APDS9960 ambient illuminance (Lux).
10. `batteryVoltage` (`float`, 4B): Filtered 18650 cell voltage via resistor divider (V).
11. `trackingMode` (`uint8`, 1B): `0=INIT, 1=STANDBY, 2=ASTRONOMICAL, 3=HYBRID, 4=THERMAL_DERATE, 5=PARKED_NIGHT, 6=MANUAL, 7=STEP_HOLD`.
12. `errorFlags` (`uint32`, 4B): Active alert bitmask (Watchdog, I2C, RTC power, IMU mismatch, low battery, drift).
13. `panelBusVoltageV` (`float`, 4B): Filtered INA260 solar panel voltage (V).
14. `panelCurrentMA` (`float`, 4B): Filtered INA260 solar panel current (mA).
15. `panelPowerMW` (`float`, 4B): Filtered INA260 solar panel power (mW).
16. `statusBits` (`uint8`, 1B): Bitmask (`0x01`: Power Valid, `0x02`: Charging, `0x04`: Batt Low, `0x08`: Batt Critical, `0x10`: Spectral Valid, `0x20`: ML Valid).
17. `mlPredictedClass` (`uint8`, 1B): Edge Impulse v1.0.2 winning class (`0=Artificial light, 1=Indoor, 2=No light, 3=Overcast, 4=Sun, 255=Unknown`).
18. `mlScores[5]` (`5 x float`, 20B): Probabilities (`0.0–1.0`) for `[Artificial light, Indoor, No light, Overcast, Sun]`.

### 2. Spectral Packet (`BLESpectrumPacket`, Rev 2 — 32 bytes, backwards-compatible with 30-byte Rev 1)
Packed as little-endian `<14HBBH`:
- `channels[14]` (`14 x uint16`, 28B): 14 filtered spectral counts (F1-405, F2-425, F3-475, F4-515, F5-550, F6-640, F7-690, F8-745, FZ-450, FY-555, FXL-600, NIR-855, CLEAR-A, CLEAR-B).
- `gainIndex` (`uint8`, 1B): AS7343 gain index code.
- `flags` (`uint8`, 1B): Bit 0 = Saturated.
- `flickerHz` (`uint16`, 2B): Detected mains light flicker frequency (`0`, `100`, or `120` Hz; unfiltered).

### 3. Remote Control Commands
Written to `char_control_uuid` (`...0002`):
- **Set Tracking Mode (`0x01`)**: `[0x01, uint8 mode_id]`
- **Set Manual Angles (`0x02`)**: `[0x02, float pan (4B LE), float tilt (4B LE)]`
- **Zero-Calibrate IMU (`0x03`)**: `[0x03]`
- **Toggle Optical Trim (`0x04`)**: `[0x04, uint8 enable (0 or 1)]`
- **Toggle Thermal Derate (`0x05`)**: `[0x05, uint8 enable (0 or 1)]`
- **Force I2C Bus Recovery (`0x06`)**: `[0x06]`
- **Toggle Step-and-Hold (`0x07`)**: `[0x07, uint8 enable (0 or 1)]`

---

## WebRTC, WebSocket & REST Endpoints for Local PC Web Interface (Port `8080`)

| Endpoint | Protocol | Purpose |
|---|---|---|
| `POST /api/offer` | HTTP JSON | WebRTC SDP Offer/Answer exchange (attaches `CameraTrack` + DataChannels `telemetry`, `spectrum`, `control`) |
| `GET /ws` | WebSocket | Parallel transport: streams live `telemetry`, `spectrum`, and `ble_connection` JSON packets; accepts camera & BLE commands |
| `GET /api/status` | HTTP JSON | Full snapshot of Pi board, detected camera model, BLE connection state, latest telemetry & spectrum |
| `POST /api/control` | HTTP JSON | Unified command endpoint for both Camera (`set_focus`, `set_zoom`, `set_rotation`, `set_dof`, `reset_controls`) and 33BLE (`set_tracker_mode`, `set_manual_angles`, `calibrate_imu`, `toggle_optical`, `toggle_thermal`, `toggle_step_hold`, `recover_i2c`, `sync_rtc`) |
| `GET /api/capture?resolution=4k` | HTTP JPEG | Captures and downloads a high-resolution JPEG still directly to the PC |
| `GET /api/logs/telemetry` | HTTP CSV | Downloads `logs/telemetry.csv` to the PC |
| `GET /api/logs/spectrum` | HTTP CSV | Downloads `logs/spectrum.csv` to the PC |
| `POST /api/restart_camera` | HTTP JSON | Restarts `Picamera2` hardware without dropping WebRTC/WebSocket connections |
| `POST /api/restart_ble` | HTTP JSON | Triggers BLE relay reconnect to `SolarTracker-MCU` |

---

## Raspberry Pi Quickstart Installation

### 1. Clone or Copy Files to Raspberry Pi (Zero 2 W / Pi 4 / Pi 5)
Place the contents of this folder onto your Raspberry Pi (e.g. `/home/pi/solar_tracker`).

### 2. Run Automated Setup Script
```bash
chmod +x install.sh
./install.sh
```
This script automatically:
- Installs `python3-picamera2`, `python3-opencv`, `bluez`, `bluetooth`, `libglib2.0-dev`, `python3-venv`, and FFmpeg/WebRTC native libraries (`libavformat-dev`, `libopus-dev`, `libvpx-dev`, `libsrtp2-dev`)
- Ensures `camera_auto_detect=1` is set in `/boot/firmware/config.txt` and Bluetooth is unblocked via `rfkill` on `hci0`
- Configures a Python virtual environment (`--system-site-packages`) with `aiortc`, `av`, `bleak`, `PyYAML`, `aiohttp`, and `numpy`
- Installs and enables the `solar_tracker_ble.service` systemd service to auto-start on boot

---

## Running & Testing

### Test 1: Verify Camera & Hardware Detection
```bash
source venv/bin/activate
python camera_diag.py
```

### Test 2: Verify BLE Hardware Scanning & Handshake
Run the standalone diagnostic utility to verify signal strength (RSSI), GATT enumeration, and MTU:
```bash
source venv/bin/activate
python test_connection.py
```

### Test 3: Interactive CLI & Control Console
Launch the interactive command console to observe live telemetry and dispatch commands:
```bash
python cli.py
```
Supported CLI commands:
- `status`: Show formatted snapshot of panel angles, sun ephemeris, IMU, battery, and INA260 power.
- `spectrum`: Display breakdown of the 14 AS7343 spectral channels and Flicker Hz.
- `stream on`: Stream one-line live telemetry directly in the terminal.
- `mode <0-6 | HYBRID | MANUAL | PARK>`: Switch tracking mode.
- `angles <pan> <tilt>`: Manually drive servos (e.g. `angles 90 45`).
- `cal`: Zero-calibrate panel IMU attitude.
- `optical on/off`: Toggle optical fine-tuning trim.
- `thermal on/off`: Toggle thermal derating control.
- `step_hold on/off`: Toggle Phase 9 step-and-hold low-power mode.
- `sync_rtc`: Push Pi NTP-synchronized clock to Arduino RTC.
- `reset_i2c`: Trigger clock-toggling recovery on the I2C bus.

### Test 4: Autonomous Background Daemon (BLE + WebRTC Server)
Run as a background systemd service for 24/7 autonomous data collection, RTC sync, and WebRTC camera streaming:
```bash
sudo systemctl start solar_tracker_ble.service
sudo systemctl status solar_tracker_ble.service
```

Inspect live service logs:
```bash
journalctl -u solar_tracker_ble.service -f
```

---

## Log Output

When enabled in `config.yaml`, continuous metrics are appended to CSV files in `logs/` (and can also be downloaded or recorded directly on the PC Web Interface):
- `logs/telemetry.csv`: Tracking mode, servo pan/tilt, sun ephemeris, filtered panel temperature, filtered ambient lux, filtered battery voltage, filtered solar panel voltage/current/power, and alert bitmasks.
- `logs/spectrum.csv`: 14-channel filtered spectral counts, sensor gain index, saturation flag, and unfiltered `flicker_hz`.

---

## Troubleshooting Checklist

1. **BLE Device Not Found (`SolarTracker-MCU`)**:
   - Verify that the Arduino Nano 33 BLE Sense is powered and that its LED / Serial monitor indicates `[BLE] GATT Server active and advertising`.
   - Note that in Phase 9 Step-and-Hold sleep mode, the Arduino only advertises BLE during its active radio window (`BLE_WINDOW_MS`) after waking up.
   - Ensure no other client (e.g. nRF Connect mobile app or another laptop) is actively holding the single BLE connection.
   - On the Raspberry Pi, verify Bluetooth status:
     ```bash
     sudo rfkill list bluetooth
     sudo rfkill unblock bluetooth
     sudo hciconfig hci0 up
     bluetoothctl power on
     ```

2. **Permission Denied for Bluetooth on Raspberry Pi**:
   - The user running the script must belong to the `bluetooth` (and `video` for camera) groups:
     ```bash
     sudo usermod -aG bluetooth,video $USER
     ```

3. **CSI Camera Not Detected (`rpicam-hello --list-cameras` shows no cameras)**:
   - Run `python camera_diag.py` to inspect board and camera detection.
   - Power off the Pi, reseat the CSI ribbon cable, and verify the silver contacts face the correct direction for your board (on Pi 5 and Pi Zero 2 W, the narrow 22-pin connector requires a 22-pin to 15-pin adapter cable for standard cameras).
   - Confirm `/boot/firmware/config.txt` (or `/boot/config.txt`) contains `camera_auto_detect=1` and reboot (`sudo reboot`).
   - Do **not** enable `start_x=1` or legacy `bcm2835-v4l2` camera stack on Bookworm/Bullseye, as `Picamera2` requires the modern `libcamera` stack.

4. **`ModuleNotFoundError: No module named 'picamera2'` inside `venv`**:
   - `python3-picamera2` is installed via APT (`sudo apt install -y python3-picamera2`) because it links against system `libcamera` bindings.
   - The virtual environment **must** be created with `--system-site-packages`:
     ```bash
     rm -rf venv
     python3 -m venv --system-site-packages venv
     source venv/bin/activate
     pip install -r requirements.txt
     ```

5. **Autofocus Commands Ignored on Camera v1 / v2 / HQ**:
   - Only **Camera Module 3 (`IMX708`)** has motorized PDAF autofocus hardware (`AfMode` / `LensPosition`).
   - Older **Camera v1 (`OV5647`)**, **Camera v2 (`IMX219`)**, **HQ (`IMX477`)**, and **Global Shutter (`IMX296`)** have fixed or manual-ring lenses. `solar_tracker/camera.py` automatically detects this and skips `AfMode` so `libcamera` never throws an error, while digital zoom (`ScalerCrop`), flips, rotation, and image processing continue to work on all models.

6. **High CPU or CMA Memory Allocation Failure on Pi Zero 2 W**:
   - Pi Zero 2 W has 512 MB total RAM. `solar_tracker/camera.py` automatically sets `buffer_count=2` on Zero 2 W.
   - If capturing 4K stills or running heavy OpenCV filters causes memory pressure on Zero 2 W, keep `engine: "webgl"` (client-side GPU processing on the PC) or lower `camera.stream.fps` to `15`–`20` in `config.yaml`.

7. **WebRTC Video Does Not Connect from Local PC Browser**:
   - Verify the Pi service is listening on port `8080`: `curl http://<pi-ip>:8080/api/status`.
   - Ensure port `8080/tcp` and UDP ephemeral ports are not blocked by `ufw` or Windows Firewall on your local Wi-Fi/LAN.
   - Even if UDP WebRTC is blocked on a restricted network, `ws://<pi-ip>:8080/ws` (WebSocket) and `/api/status` + `/api/capture` (HTTP TCP) will still stream all 33BLE telemetry, spectral data, and JPEG snapshots to the PC.

8. **Running in Mock Mode**:
   - If executed on a system without Bluetooth LE hardware, without `bleak` installed, or without a physical Pi Camera attached, the gateway automatically falls back to **MOCK MODE**, simulating realistic sun trajectories, panel movement, sensor readings, and an animated video test pattern for rapid PC UI development.
