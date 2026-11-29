# Smart Plant Watering - Group 3 - Huimin Li

Submission folder: `Smart_Plant_Watering_Group3_HuiminLi`

## Main programs

| File | Board and responsibility |
|---|---|
| `firmware/hub/hub.ino` | Central Hub: air sensor, watering decisions, local dashboard, MQTT cloud connection |
| `firmware/node/node.ino` | Desk station: soil sensor, water-level sensor, timed pump control, ESP-NOW feedback |
| `firmware/pump_test/pump_test.ino` | Separate pump commissioning sketch; upload only for a supervised pump test |

The Hub and desk station are separate ESP32 boards. Each main sketch contains Arduino `setup()` and `loop()`. Keep each `.ino` filename matched to its containing folder.

Shared controller, FIR filter, radio protocol, storage, pump limits and timing diagnostics are in `firmware/libraries/PlantCommon/src`.

## Dependencies and build

Target board: DFRobot FireBeetle 2 ESP32-E (`esp32:esp32:dfrobot_firebeetle2_esp32e`). The project was compiled with Espressif Arduino core 3.3.12. The Hub uses Adafruit SHT31 Library 2.2.2 and its Library Manager dependencies. ESP-NOW, Wi-Fi, MQTT and FreeRTOS headers come from the ESP32 core.

In Arduino IDE:

1. Install the ESP32 board package and Adafruit SHT31 library with its dependencies.
2. Copy `firmware/libraries/PlantCommon` into the Arduino sketchbook `libraries` folder.
3. Open `firmware/hub/hub.ino` or `firmware/node/node.ino`.
4. Select FireBeetle 2 ESP32-E and the connected board port, then Verify or Upload.

Alternatively, with `arduino-cli` configured and available on PATH, run from this submission folder:

```powershell
arduino-cli compile --fqbn esp32:esp32:dfrobot_firebeetle2_esp32e --libraries firmware/libraries firmware/hub
arduino-cli compile --fqbn esp32:esp32:dfrobot_firebeetle2_esp32e --libraries firmware/libraries firmware/node
```

The existing PowerShell build/upload/test helpers in `tools` retain the development computer's tool locations. Use the Arduino IDE or CLI commands above on another computer, or adjust those helper paths locally.

## Local configuration

Private passwords and radio encryption keys are excluded. Both sketches can compile without private configuration, but paired ESP-NOW operation requires provisioning and cloud access requires credentials.

- Generate radio configuration with `python tools/provision.py --hub-mac AA:BB:CC:DD:EE:02 --node-mac AA:BB:CC:DD:EE:04`, replacing both example addresses with the boards' STA MAC addresses. It creates private `firmware/libraries/PlantCommon/src/PlantSecretsLocal.h`. Upload both boards using the same generated configuration.
- Run `python tools/configure_cloud.py` to enter Wi-Fi and MQTT settings locally. Alternatively, copy `firmware/hub/PlantCloudLocal.example.h` to `PlantCloudLocal.h` and fill in local credentials.
- Keep both generated private headers out of GitHub. Their paths are in `.gitignore`.
- The Hub needs a 2.4 GHz internet Wi-Fi connection for cloud access.

## Dashboard and supporting source

- `web/dashboard.html`: local dashboard source, embedded in `firmware/hub/Dashboard.h`.
- `python tools/embed_web.py`: regenerate that header after editing the local dashboard.
- `web/remote.html`, `web/mqtt-transport.js`, `web/vendor`: remote browser dashboard and MQTT client. Serve `web` using a static web server and open `remote.html`; enter broker credentials in the page.
- `monitoring/plant_monitor_flow.json`: optional Node-RED telemetry logger.
- `tests`: source tests for the controller, pump guards, FIR, timing, radio recovery, dashboard and provisioning.

This package contains source code, configuration examples, required third-party license notices and these build instructions. It excludes documents, presentations, simulations, Wokwi, Archive, Codex instruction files, telemetry recordings, generated binaries and private credentials.
