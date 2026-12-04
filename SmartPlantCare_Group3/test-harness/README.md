# PC test harness for the PlantCare firmware (v0.4.5)

This runs the real `PlantCare.ino` on a PC, without changing it, and checks 25 behaviours one by one. The first version of this harness was lost. Only its printed results (`test-evidence/firmware-tests-bench-unit.txt`) were kept, so these 25 tests were written again from that list of test titles. The checks are new, so they are not guaranteed to be identical to the first ones.

## What is here

- `harness.cpp`: the test driver and the stand-ins for the hardware (clock, pins, ADC, I2C, DHT11 timing, Wi-Fi, MQTT, deep sleep, flash).
- `stubs/`: small replacements for the Arduino and ESP32 libraries. Copied from `../sim/stubs/`, with the BME280, BH1750 and MQTT stubs changed so the tests can control them.
- `secrets.h`: dummy Wi-Fi and MQTT values, no real logins. Feature switches come from `build.sh`.
- `build.sh`: builds two programs from the same firmware file.
- `logs/`: serial log and MQTT messages of the last run (written when you pass a folder).

## Build and run

Needs Linux or WSL with g++ and the ArduinoJson 7 source.

    ./build.sh ../PlantCare/PlantCare.ino /path/to/ArduinoJson/src
    mkdir -p logs/bench logs/ship
    ./harness_bench logs/bench     # the 25 tests, simulator settings
    ./harness_ship  logs/ship      # extra checks with the shipping settings

The programs print PASS or FAIL for each test with the measured numbers and end with a RESULT line. The exit code is 1 if any test failed.

## Settings used

- `harness_bench`: `SIMULATION=1`, `SIM_DEEP_SLEEP=1`, `ALLOW_SIM_BATT=1`, `DHT_TYPE=11`. That gives a 3 s pulse, 5 s soak, 2 mL/s (6 mL per pulse), 36 mL daily cap, 60 s lockout, 20 s wake and 60 s / 120 s sleep for low / critical battery. `SIM_DEEP_SLEEP=1` makes `loop()` end in deep sleep like the real chip.
- `harness_ship`: `SIMULATION=0`, `ALLOW_SIM_BATT=0`. That gives a 2 s pulse, 60 s soak, 20 mL/s, 400 mL cap, 1800 s lockout and a 15 minute wake.

## What the tests can control

The tests can set or change:

- Moisture ADC readings: a list per wake, or a simple pot model where the pump raises the moisture.
- The float switch, and a pump pin stuck HIGH at boot.
- Whether the INA219 is present, with its bus voltage and current. The same for the BME280 and BH1750.
- The DHT11 on GPIO14: valid frame, bad checksum or unplugged. The line level is made from `micros()` and the sensor only answers to a start pulse of 18 ms or more.
- Wi-Fi up or down, and MQTT connect or publish failing.
- Messages on `/config` and `/cmd`, delivered from `mqtt.loop()` at a set time after subscribing.
- The reset reason: deep sleep wake, power-on or brown-out. A power-on or brown-out clears the RTC variables and keeps the saved settings, like the real chip.
- A crash in the middle of a pulse.

At every boot the harness also puts the firmware's `cfg` settings back to their compiled-in values and clears `pumpsInhibited`, because a real reboot would do that and a PC program would not.

## What changed for v0.4.5

- Test 2 now also checks that `water_ml_today` stays 0 and that no `no_rise` fault or alert appears while the pumps are inhibited.
- Test 12 now expects the `pump_time_limit` alert (a pulse request over 30 s is clamped and the alert comes at the next wake). The check is strict.
- Shipping check (a) now expects the 1800 s lockout to block the wake after a watering and prints how many wakes it blocked. The brown-out check uses 1800 s.
- Shipping check (b) expects `water_ml_today` to stay 0 and no fault to latch while the pin is stuck HIGH.

## What it does not cover

- Real timing of Wi-Fi, MQTT, the DHT11 and the sensors. Delays are fixed numbers.
- Real battery discharge, pump current spikes and brown-outs caused by them.
- A divider reading under 0.5 V is replaced by 3.90 V in the simulator build (firmware code for Wokwi), so "battery wire off" is tested with the INA219 and with a small non-zero divider voltage.
- The first boot after power-on starts the lockout (the firmware does that on purpose), so tests that need a running unit start as a deep sleep wake.

## Results

See `../test-evidence/firmware-tests-v0.4.5-rebuilt-harness-2026-12-02.txt` and `../test-evidence/firmware-tests-v0.4.5-rebuilt-harness-shipping-settings-2026-12-02.txt`.
