# PlantCare firmware (v0.4.5)

`PlantCare.ino` is the firmware for pot01. Before flashing it, upload `../BenchTest/BenchTest.ino` with the parts on the breadboard and check each one (Serial Monitor at 115200, line ending "Newline", type `h` for the menu).

## Setup

1. Boards Manager: "esp32 by Espressif Systems" (we used 2.0.9). Board: ESP32 Dev Module.
2. Libraries: Adafruit BME280 Library (it pulls in Adafruit Unified Sensor and Adafruit BusIO), BH1750 by Christopher Laws, PubSubClient by Nick O'Leary and ArduinoJson 7.x. No library is needed for the INA219 or the DHT11.
3. Copy `secrets.example.h` to `secrets.h` here and next to `BenchTest.ino`, and fill in Wi-Fi and the server. Use the laptop server's IP, port 1883, no user or password and `USE_TLS 0`. (Only a later cloud server would use port 8883 and `USE_TLS 1`.)
4. If Windows doesn't show a COM port, install the Silicon Labs CP210x driver.

Unplug the 5 V wire from the DKARDU before connecting the USB cable to upload.

`ALLOW_SIM_BATT` should stay 0 on the real plant. Setting it to 1 lets the dashboard send a fake battery voltage, which is only for testing the low-battery behaviour on the bench.

## Pins

| Pin | Part |
|---|---|
| GPIO34 | moisture sensor signal |
| GPIO25 | moisture sensor power (switched on only while reading) |
| GPIO14 | DHT11 data |
| GPIO21 / 22 | I2C SDA / SCL: INA219 (0x40), BH1750 (0x23, optional) |
| GPIO27 | float switch to GND |
| GPIO26 | pump MOSFET gate (220 ohm series, 100k to GND) |

The other pins listed at the top of `PlantCare.ino` (dosing pump, RS485 probe, grow light) are for optional parts that pot01 doesn't have.

## What it does each wake

It forces the pump off, reads the sensors and the battery, and decides on watering with Wi-Fi off. It only waters after three dry readings in a row, in pulses with a soak in between, until the soil reaches the target or the pulse limit. There's a lockout after watering (30 min on the real unit, 60 s in the simulator) and a daily limit. Then it connects, sends telemetry and state over MQTT, picks up new settings and goes back to sleep. The day's water total and a no-rise fault are also saved in flash, so a power cut or reset doesn't clear them.

## What changed in v0.4.5 (Dec 2)

- A pump pulse longer than 30 s asked for over MQTT is cut to 30 s and now also raises the `pump_time_limit` alert at the next wake.
- If a pump pin is found stuck on (HIGH) at boot, watering is skipped: no water is counted in the day's total and the no-rise fault does not latch.
- The lockout after watering is now 30 min (1800 s), was 15 min. The dashboard default `lockout_s` is now 1800.

These were found by the rebuilt PC test harness (`../test-harness`, 25 of 25 cases and 5 of 5 shipping-settings checks pass). The Wokwi run of Nov 29 was on v0.4.4 and was not redone on v0.4.5. The ESP32 compile log is also from v0.4.4.
