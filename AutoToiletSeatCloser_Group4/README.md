# Automated Toilet Seat Closing System (SEP 769, Group 4)

A Raspberry Pi Pico W (MicroPython) on the toilet tank reads an IR sensor and, when the seat has been left up, drives two MG90S servos (Scotch-yoke pushers) to close it. Detection, the auto-close timer and the servos run on the Pico, and they keep working without a network. Over WiFi the Pico talks MQTT to a Raspberry Pi 3B. The Pi runs the Mosquitto broker, an MQTT bridge, SQLite and a NiceGUI web app. The web app shows the live state, has a manual close button and the timer setting, and shows the history.

- Authors: Xingjian Zhao, Andrew Poyton, Desheng Hao. SEP 769 Cyber Physical Systems, McMaster University, Group 4.
- This code needs the hardware (Pico W, IR module, servos) to run end to end.

## Architecture

```
IR sensor (GP16) --> Pico W <--(WiFi, MQTT)--> Mosquitto on Pi 3B <--> app.py (NiceGUI web app) <--> browser
2x servo (GP14/15) <--  |  state machine                                 |  mqtt_bridge.py: stores messages, sends commands
                        |  DOWN/UP/CLOSING/FAULT                         |  db.py: SQLite history and settings
                        |  auto-close timer, works offline               (the bridge runs inside the web app process)
```

## Files

| File | Purpose |
| --- | --- |
| `pico/main.py` | Entry point: WiFi, NTP, watchdog, builds everything and runs the main loop |
| `pico/seat_controller.py` | Seat state machine: debounce, auto-close timer, close + verify, MQTT messages |
| `pico/pico_hardware.py` | IR sensor input and the two servos (synced ramp, PWM off after each move) |
| `pico/net_watch.py` | Keeps WiFi joined, polls MQTT, logs each outage to the Pi and `net.log` |
| `pico/clock.py` | Millisecond timing, watchdog feeding, UTC timestamps |
| `pico/settings_store.py` | Saves the timer setting to flash as JSON |
| `pico/config.py` | WiFi, broker IP, pins, servo endpoints, default timer |
| `shared/seat_topics.py` | The MQTT contract: topic names, states, reasons, timer limits |
| `shared/mqtt_service.py` | QoS 1 MQTT client used by both sides; reconnects and queues while offline |
| `shared/umqtt_simple.py` | Vendored micropython-lib MQTT client (MIT) |
| `shared/mp_socket.py` | Lets umqtt_simple run on normal Python (Pi only) |
| `pi/app.py` | Web app: login, live state, Close button, timer, history tables |
| `pi/mqtt_bridge.py` | Receives Pico messages, stores them, sends commands, syncs the timer |
| `pi/db.py` | SQLite schema and queries (state events, up sessions, commands, logs, settings) |
| `pi/cfg.py` | Loads `pi/config.py` with defaults |
| `pi/config.py` | Broker address, web port, web password, storage secret |
| `pi/requirements.txt` | Python dependencies (NiceGUI) |
| `pi/seat-web.service` | systemd unit that starts the web app at boot |

## Hardware pins (Pico W)

- GP14: left servo PWM. GP15: right servo PWM (servos are powered from the 4x AA rail).
- GP16: IR obstacle module OUT, active-low (LOW = lid detected = seat up). The module is powered from 3V3.

## MQTT topics

- `seat/state` (Pico to Pi, retained): state changes `{state, prev, reason, up_for_s, ts, seq, boot}`.
- `seat/cmd` (Pi to Pico, not retained): `{"cmd": "close"}` or `{"cmd": "set_timer", "seconds": N}`. N is 0 (off) or 5 to 600.
- `seat/log` (Pico to Pi): events and errors `{level, event, msg, ts, seq, boot}`.
- `seat/status` (Pico to Pi, retained, plain text): `online`, `offline:clean`, or `offline:unexpected` (the last will).
- `seat/config` (Pico to Pi, retained): the timer the Pico is using `{auto_close_s, ts}`.

## How to run

**Raspberry Pi 3B** (Raspberry Pi OS, Python 3.11 or newer). Keep `pi/` and `shared/` side by side, because `mqtt_bridge.py` imports from `../shared`.

1. Install Mosquitto: `sudo apt install mosquitto mosquitto-clients`.
2. Let the Pico connect from the network. Add a single config file in `/etc/mosquitto/conf.d/` containing `listener 1883 0.0.0.0` and `allow_anonymous true`, then run `sudo systemctl restart mosquitto`. Only one file may define port 1883.
3. In `pi/`, set up Python: `python3 -m venv .venv`, then `.venv/bin/python -m pip install -r requirements.txt`.
4. Edit `pi/config.py` and set `WEB_PASSWORD` and `STORAGE_SECRET`.
5. Test it with `.venv/bin/python app.py`.
6. Run it at boot. First, in `seat-web.service`, set `User`, `WorkingDirectory` and `ExecStart` to where this folder is. Then:
   ```
   sudo cp seat-web.service /etc/systemd/system/
   sudo systemctl daemon-reload
   sudo systemctl enable --now seat-web
   ```
7. Open `http://<pi-ip>:8080` and log in with `WEB_PASSWORD`.

**Pico W**

1. Flash the MicroPython firmware for the Pico W.
2. Edit `pico/config.py`. Set `WIFI_SSID`, `WIFI_PASSWORD` and `MQTT_HOST` (the Pi's IP), and the servo endpoints if your servos differ.
3. Copy `pico/*.py` to the Pico's root.
4. Copy `shared/mqtt_service.py`, `shared/seat_topics.py` and `shared/umqtt_simple.py` into the Pico's `lib/` folder. `mp_socket.py` is not needed on the Pico. Tools such as MicroPico or `mpremote` can do the copying.
5. Reset the Pico. `main.py` starts by itself.

## AI use and third-party code

- **Generative AI:** The group designed the system architecture, the state machine and the messaging between the Pico and the Pi. Claude (Anthropic), used through Claude Code, helped write, debug and review the code that carries out that design, on both the Pico and the Pi. Where Claude suggested an approach, the group evaluated it before adopting it. The group reviewed, ran and tested all of the code on the hardware before submission.
- **`shared/umqtt_simple.py`:** `umqtt.simple` from [micropython-lib](https://github.com/micropython/micropython-lib), copied unchanged (only the file is renamed) under the MIT License.
- **`pi/app.py` login page:** adapted from the NiceGUI [authentication example](https://github.com/zauberzeug/nicegui/tree/main/examples/authentication) (MIT License).
- **Libraries:** NiceGUI (web interface) and Mosquitto (MQTT broker) are installed as dependencies, not copied into this repository.
