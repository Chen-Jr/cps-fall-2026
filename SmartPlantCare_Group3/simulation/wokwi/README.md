# Wokwi simulation

This folder is a Wokwi project that runs the real firmware on a simulated ESP32 with simulated sensors. `sketch.ino` is a copy of `firmware/PlantCare/PlantCare.ino` (v0.4.5). The `secrets.h` here puts it into simulator mode (`SIMULATION 1`, a DHT22 because Wokwi has no DHT11, and Wokwi's own Wi-Fi). If the firmware changes, copy `PlantCare.ino` over `sketch.ino` again.

We ran it on wokwi.com on Nov 15 with firmware v0.4.1. The serial log is in `test-evidence-wokwi-run-2026-11-15.txt`. Boot safety, sensor detection, the 3-reading rule, pulse-and-soak watering (14 % to 51 % in 4 pulses), the lockout, MQTT and the power numbers (about 60 mA awake, 410 mA with the pump) all worked. There was one panic reset in the first wake. The firmware reported it as `unexpected_reset:panic` and carried on. We also had to fix `soil.chip.c` so its output matches Wokwi's 5 V ADC range.

We ran it again on Nov 29 with v0.4.4 pasted in (log: `test-evidence/wokwi-run-2026-11-29-v0.4.4.txt`). The restart guard line on boot, three dry readings, four pulses from 16 % to 54 %, the lockout and MQTT publishing all worked. The first wake's Wi-Fi timed out and the pot carried on with local logic.

The Wokwi runs were not redone on v0.4.5. The sketch is now v0.4.5, but the recorded Nov 29 run was on v0.4.4. The v0.4.5 changes are covered by the PC test harness (`../../test-harness/`, 25 of 25 pass) and the PC simulation re-run on v0.4.5. The saved Wokwi project still has v0.4.1, so paste the current `sketch.ino` into it before using it again.

## Parts

| Part | Stands in for | Pin |
|---|---|---|
| soil chip (custom) | the pot and moisture sensor; dries over time, gets wetter when the pump runs | GPIO34, watches GPIO26 |
| DHT22 | the DHT11 | GPIO14 |
| BH1750 chip (custom) | light sensor, I2C 0x23 | 21/22 |
| INA219 chip (custom) | battery voltage and current (current goes up while the pump runs) | 21/22, watches GPIO26 |
| slide switch | float switch | GPIO27 |
| blue LED | water pump | GPIO26 |
| yellow LED | nutrient pump (not on pot01) | GPIO32 |
| white LED | grow light (not on pot01) | GPIO13 |
| red button | reset | EN |

Wokwi doesn't have a BH1750 or INA219, so the custom chips copy their registers.

## Setting it up

1. On wokwi.com start a new ESP32 (Arduino) project.
2. Replace `sketch.ino` and `diagram.json` with the ones here.
3. Add the other files with "New file" in the file menu, using the same names: `secrets.h`, `libraries.txt`, `wokwi-api.h`, and the `.chip.json` and `.chip.c` files for soil, bh1750 and ina219.
4. Press Start. It compiles the sketch and the three chips. Save the project to get a link.

Change the end of `PLANT_ID` in `secrets.h` to something of your own. The simulator sends to a public test broker that anyone can read, so don't use real names. It never talks to our server.

## Things to try

Click a chip to get its sliders. The soil chip has a mode (0 = drying and watering, 1 = manual), a manual moisture value, drying and wetting rates, and a fault setting (1 = wire off, 2 = sensor out of the soil). The INA219 has the battery voltage. The slide switch is the tank.

Times are shortened in the simulator: it wakes every 20 s instead of 15 min, soaks 5 s instead of 60 s, the lockout is 60 s, and the daily limit is 36 mL. Reset clears the day's counters and faults but not the soil.

What we checked, and the line to look for in the serial log:

- Reset 10 times: the pump LED never comes on and each boot prints `[BOOT] pumps OFF verified`.
- One dry reading (manual moisture 20) then wet again: `dry reading 1 of 3`, then `dry count reset`, no watering.
- Sensor wire off (fault 1): `[ALERT] sensor_fault:moisture`.
- Tank empty (flip the switch): `[ALERT] reservoir_empty`, no watering even after three dry readings.
- Dry soil with the tank full: pulses about 5 s apart, they stop at 55 % or after 4 pulses, then `watering paused: lockout`, and later `[ALERT] daily_cap_reached` at 36 mL.
- Sensor out of the soil (fault 2): 4 pulses, then `[ALERT] no_rise` and watering stays blocked.
- Battery 3.35 V: `[ALERT] low_battery`, no pumping, shorter sleep. At 3.15 V it skips Wi-Fi completely.

The 30 s pump limit can't be tested in Wokwi because the simulator isn't connected to the dashboard. It's covered by the PC tests in `../../sim` and in `test-evidence`.

If Wokwi gives a compile error for a library, add it by name in the Library Manager tab.
