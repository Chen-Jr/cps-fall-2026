# Project 769 — PC-Side Web View Console (`Web view/`)

This folder contains the **PC-side Web View application** for Project 769. It connects over LAN/Wi-Fi to the Raspberry Pi (`Pi camera` WebRTC + BLE Gateway) to display the live camera stream, control the Arduino Nano 33 BLE Sense (including Phase 11 Demo Mode & RTC Date/Time Setup), visualize live telemetry (`Bar Chart`, `Box Plot`, `Histogram`, `Time Series`, `14-Ch Spectrum`), and save files directly onto the PC.

---

## Quick Start on Windows PC

### Option A — Launch with Local PC Disk-Save Server (Recommended)
Double-click [start_webview.bat](file:///d:/Program/GA%20program/Project%20769/Web%20view/start_webview.bat) or run in terminal:
```powershell
python "d:\Program\GA program\Project 769\Web view\pc_server.py"
```
* Opens `http://127.0.0.1:5050` in your browser.
* All saved CSVs, JSONs, camera frames, and chart PNGs are automatically written directly to:
  `D:\Program\GA program\Project 769\Web view\saved_data\` (and also downloaded by the browser).

### Option B — Open `index.html` Directly
You can also double-click [index.html](file:///d:/Program/GA%20program/Project%20769/Web%20view/index.html) directly in Chrome/Edge.
* Enter your Raspberry Pi's IP & port in the top bar **`Pi Host:`** box (e.g. `192.168.1.100:8080` or `raspberrypi.local:8080`) and click **`🔌 Connect Pi (WebRTC + WS)`**.
* Or click **`🧪 Live Demo Sim: ON`** in the top bar to test all 5 chart modes (`Bar Chart`, `Box Plot`, `Histogram`, `Time Series`, `14-Ch Spectrum`) and the Phase 11 3-Singularity trajectory offline on your PC.

---

## Layout & Features

1. **Top Bar (Connection & System Controls):**
   * **Pi Host Input (`Pi Host:`)**: Set Raspberry Pi IP/hostname (`raspberrypi.local:8080`) and connect WebRTC video + WebSocket/DataChannel telemetry.
   * **Phase 11 Fixed-Path Demo & Mode Controls**: Start/Stop Phase 11 3-Singularity Demo (`CMD_DEMO_MODE = 0x09`), trigger Phase 9b Step 5 Safe `2.5°` Tilt Gear Probe & Homing (`CMD_RUN_HOMING = 0x08`), switch tracking modes, or toggle Step-and-Hold.
   * **RTC Date & Time Setup (`CHAR_TIMESYNC 19B10003`)**: Pick any custom date & time or click **`Sync PC Clock`** to update the Arduino's DS3231/DS1302 RTC.
   * **Manual Servo Override (`S1→S2`) & Diagnostics**: Command Pan/Tilt angles, calibrate IMU, recover I2C, or toggle thermal derating.
2. **Left Side (Pi Camera Live Stream & Phase 11 Trajectory):**
   * **WebRTC Video Player** with HUD overlay, `4K JPEG Capture`, `Save Frame PNG`, `AF Trigger`, `Auto/Manual Focus Slider`, `Digital Zoom (1.0x–4.0x)`, `Rotate/Flip`, and `Image Filter` (`RGB`, `Grayscale`, `High Contrast`, `Sobel Edges`, `Thermal Jet`).
   * **Phase 11 2D Sky-Dome Visualizer** showing the 5 waypoints (`WP1`–`WP5`), the `85°` Singularity #3 zenith keyhole ring, the `0°` North hard-stop seam, and the active waypoint card.
3. **Right Side (Telemetry Multi-Chart Viewer & Live Readouts):**
   * **Switch Buttons for 5 Chart Modes:**
     * `📊 Bar Chart` (Current vs Rolling Mean $\mu$ vs Max)
     * `📦 Box Plot` (5-number summary `Min`, `Q1`, `Median`, `Q3`, `Max`, `1.5×IQR` whiskers, `◊ Mean`, and `• Outliers` — supports both **Multi-Metric Normalized 0–100%** and **Single-Metric Exact Units**)
     * `📈 Histogram` (`12 / 20 / 30` bins with fitted **Gaussian normal distribution curve** + vertical `Mean` & `Median` lines)
     * `〰 Time Series` (Multi-line rolling waveforms)
     * `🌈 14-Ch Spectrum` (Wavelength-colored `415nm`–`855nm` AS7343 spectral bars + peak-hold envelope)
   * **Live Telemetry & Edge Impulse v1.0.2 ML (5 Outputs)**: Real-time probability bars for `Sun (Track)`, `Overcast (Save Power)`, `No light`, `Indoor`, and `Artificial light`, plus the 14-channel AS7343 count grid.
4. **Bottom Bar (Event Log & Local PC File Save Manager):**
   * Timestamped console log + one-click local PC save for **Telemetry CSV**, **Spectrum CSV**, **Full Session JSON (with Box-Plot/Histogram Stats)**, and **Chart PNG** into `Web view\saved_data\`.

