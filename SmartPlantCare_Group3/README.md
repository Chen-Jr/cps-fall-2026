# Smart Plant Care System

This is our project for SEP 769 (Cyber-Physical Systems) at McMaster, group 3, fall 2026.

We built a pot that is meant to water its own plant and runs on solar power, with a phone dashboard to see what it is doing. There is only one unit, called `pot01`. No plant was available for our trial, so the real unit ran with an empty pot and no soil. Every 15 minutes the ESP32 wakes up, reads its sensors and decides on its own whether the soil is dry enough to water (Wi-Fi is off while it decides, to save power). If it is, it waters in short pulses and waits a minute between them so the water can soak in. After that it sends what happened to a Node-RED server over MQTT and goes back to deep sleep.

## What it is made of

The parts, in the order the power flows through them:

- ESP32 DevKit V1
- one 18650 cell with a DW01 protection board and a 2 A fuse, and an INA219 to measure the battery
- a DKARDU charger/boost board, set to 5.00 V into the ESP32's VIN
- an Anker 30 W folding solar panel by the window, plus a small 5 V 2 W panel on the lid (through a 1N5819 diode). A USB phone charger can be plugged into the DKARDU as a backup when there isn't enough sun.
- a small pump on the battery, switched by an IRLZ44N on D26
- a capacitive soil moisture sensor (power on D25, signal on D34), a DHT11 on D14, a float switch on D27, and the INA219 on I2C (D21/D22, address 0x40)

Roughly like this:

```
solar panels / USB backup -> DKARDU -> 18650 + DW01 + fuse -> INA219 -> pump and ESP32
ESP32 -- Wi-Fi, MQTT (port 1883) --> laptop server (broker + Node-RED + SQLite) --> dashboard
database + lab log --> tools/analyze.py --> report figures
```

Everything sits in two clear Sterilite boxes, one nested inside the other. The 28 L box at the bottom is the water tank (we fill it to about 5.5 L). The 17 L box sits inside it and holds the box with the electronics. The pot stands on a big lidded plastic container turned upside down on the floor of the tank; it has flood holes, and the pump and float switch are in it. The pot goes up through a hole in the top box, so any water that drains out of the pot just runs back into the tank. The build steps are in `hardware/casing_box/BUILD_nested_shell.md`.

## What is in this repo

- `firmware/PlantCare`: the ESP32 firmware (v0.4.5) and `secrets.example.h`
- `firmware/BenchTest`: a small sketch to check each part from the Serial Monitor
- `simulation/wokwi`: the Wokwi project, which is the same firmware with simulated sensors
- `sim`: a PC simulation that runs the firmware against a simple model of the pot
- `server`: the Node-RED server and dashboard, a pot simulator, the analysis script, the lab log template
- `hardware/casing_box`: the nested box shell that we actually built
- `hardware/casing`: an earlier 3D-printed casing idea that we did not build
- `test-harness`: the PC test harness for the firmware (25 cases with simulator settings, 5 with shipping settings; see its README)
- `test-evidence`: compile logs, test results and the checks we did on the unused secured (TLS and logins) mode. The rebuilt test harness results and the PC simulation re-run are on v0.4.5 (Dec 2). The Wokwi run logs are from Nov 15 (v0.4.1) and Nov 29 (v0.4.4), and were not redone on v0.4.5.

## Flashing the firmware

1. Arduino IDE 2. Under File > Preferences > Additional boards manager URLs add `https://espressif.github.io/arduino-esp32/package_esp32_index.json`, then install "esp32 by Espressif Systems" version 2.0.9.
2. Libraries: PubSubClient 2.8, ArduinoJson 7.2.1, Adafruit BME280 2.2.4 (with Adafruit Unified Sensor and Adafruit BusIO) and BH1750 by Christopher Laws. The INA219 and DHT11 don't need a library.
3. Copy `firmware/PlantCare/secrets.example.h` to `secrets.h` next to `PlantCare.ino` (and next to `BenchTest.ino`) and fill in your Wi-Fi and server details. `secrets.h` is in `.gitignore`, don't commit it.
4. Choose the board "ESP32 Dev Module". Upload `BenchTest.ino` first and check every part one by one, and only then upload `PlantCare.ino`. The first line in the Serial Monitor should end with `fw 0.4.5`, which is how you know the right version is on the board.

Compile results are in `test-evidence/compile-log.txt`. The latest ESP32 compile there is v0.4.4 (Nov 29). We compiled v0.4.5 for the PC only.

## Server

To try it on a laptop, go into the `server` folder and run `npm install` and `npm start`, then open `http://localhost:1880/dashboard`. If you don't have a pot connected, `npm run sim` starts a fake one so you can see the dashboard working.

The real server runs on a laptop that is on the same Wi-Fi as the pot (a phone hotspot works too). The steps are in `server/README.md`. Before a real run starts, run `npm run fresh-start`: it saves a copy of the database and clears the test readings for pot01, so the real data starts clean.

## Analysis

Copy `plantcare.db` from the server and save the lab log as `lab_log.csv`, then run:

```
pip install pandas matplotlib tabulate openpyxl
python server/tools/analyze.py --db plantcare.db --lab lab_log.csv --plant pot01 --start "2026-11-30 18:00" --out results-pot01
```

For `--start`, use the time the real run started. The numbers end up in `results-pot01/summary.md`, with the figures next to it. If we plugged in the USB charger at any point, write "USB backup in" and "USB backup out" in the lab log, so those hours don't get counted as solar.

## About the simulation, the flow generator and the end-to-end test

We wrote the firmware before all the parts had arrived, so we tested it on a computer first. `sim/` compiles the real `PlantCare.ino` for a PC and runs it against a simple model of the pot (soil drying, the pump, the tank, and a fixed battery voltage for each scenario). All 7 scenarios pass; the results are in `sim/results/summary.md`. The Wokwi project does a similar thing in a browser, with simulated chips.

The Node-RED flow is built by `server/tools/build-flows.js` instead of being exported from the editor. We first needed two versions of it (the laptop one and a secured one with logins), and it was easier to keep them identical by making both from one script. `npm run build` makes the laptop `flows.json` that we use (`npm run build:cloud` makes the unused secured version). `server/tools/e2e-test.js` clicks through the dashboard in a browser to check that settings are saved and sent to the pot.

## Possible expansion (in the code, not fitted)

The firmware also has code for a few extra modules that pot01 doesn't use. We left them in because they are available for possible expansion: an RS485 soil probe, a dosing (nutrient) pump, a grow light, a BME280 sensor and a BH1750 light sensor. The BH1750 is used in the Wokwi simulation. They are switched off in `secrets.h`, or only used when the sensor is found at boot, so pot01 skips them. There is also an offline buffer that keeps readings when the server can't be reached. It is off by default and we didn't use it in the run.

## Safety

- The 18650 cell has no protection of its own, so always use it with the DW01 board and the fuse.
- Set the DKARDU output to 5.00 V with a multimeter before you connect the ESP32. These boards can arrive set to 9 V or more, which would damage it.
- Don't plug the USB cable into the ESP32 while the DKARDU is powering VIN.
- The firmware turns the pump off at boot and limits watering: 400 mL a day (0 turns watering off), stop when the tank is empty, a fault if moisture doesn't rise, 30 s max per pump run, no pumping below 3.40 V or if the battery reading is invalid, and no Wi-Fi below 3.20 V.

## Known limitations

- The laptop server has no logins and nothing is encrypted (MQTT on port 1883, dashboard over http), so it is only safe on a private network, like a home Wi-Fi or a phone hotspot. The firmware also supports TLS, but it doesn't check the server's certificate (`setInsecure()`). A later cloud server would need logins, a certificate for its address and `net.setCACert()` on the pot.
- The energy figures are estimates. We didn't measure the deep-sleep current on the real board.
