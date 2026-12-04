# Closed-loop simulation of PlantCare firmware v0.4.5

The unmodified firmware (PlantCare.ino v0.4.5) was compiled for a PC and run against a model of the pot: soil water with a 90 s
infiltration lag to the sensor, about 250 mL/day evapotranspiration (more in daylight), drainage back to the reservoir above 800 mL,
a 20 mL/s pump, a float switch that reads EMPTY below 500 mL, an INA219 at 0x40 and 8 counts of ADC noise. Calibration: raw 2900 in
dry air, 1300 in water (35 % = raw 2340, 55 % = raw 2020). Each scenario starts Thu Nov 19, 14:00 (Toronto time) after a power-on reset.
Scenario 7 also cuts the power at 1.5 h and at 11 h (01:00 the next day): RTC memory is cleared, flash is kept.

| # | Scenario | Result | First pump start | Pump runs | Water (mL) | Wakes | Awake s (min / median / max) | Alerts |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 1 | Dry start (30 %), 36 h | PASS | 30.1 min | 12 | 480 | 143 | 3.3 / 3.3 / 251.4 | none |
| 2 | Wet start (65 %), 12 h | PASS | none | 0 | 0 | 48 | 3.3 / 3.3 / 3.3 | none |
| 3 | Small reservoir (560 mL), dry start (10 %), 6 h | PASS | 30.1 min | 2 | 80 | 24 | 3.3 / 3.3 / 127.4 | reservoir_empty |
| 4 | Sensor out of the soil (reads dry air), 3 h | PASS | 30.1 min | 4 | 160 | 12 | 3.3 / 3.3 / 251.4 | no_rise |
| 5 | Low battery 3.35 V, 6 h | PASS | none | 0 | 0 | 6 | 3.3 / 3.3 / 3.3 | low_battery |
| 6 | Daily limit 0 mL, dry start, 3 h | PASS | none | 0 | 0 | 12 | 3.3 / 3.3 / 3.3 | none |
| 7 | Power-on restart after a no_rise fault (resets at 1.5 h and 11 h), 12 h | PASS | 30.1 min | 4 | 160 | 48 | 3.3 / 3.3 / 251.4 | no_rise |

## Checks

**Scenario 1: Dry start (30 %), 36 h**

- PASS: Waters only after 3 dry readings in a row
- PASS: Every pump run 30 s or less
- PASS: Each episode stops at 55 % or after 4 pulses
- PASS: Water per day 400 mL or less (max 320 mL)
- PASS: 30 min lockout between waterings
- PASS: Watering happened (3 episodes)

**Scenario 2: Wet start (65 %), 12 h**

- PASS: Pump never runs

**Scenario 3: Small reservoir (560 mL), dry start (10 %), 6 h**

- PASS: Waters only after 3 dry readings in a row
- PASS: Every pump run 30 s or less
- PASS: reservoir_empty alert raised
- PASS: Never starts the pump with the float at EMPTY

**Scenario 4: Sensor out of the soil (reads dry air), 3 h**

- PASS: Waters only after 3 dry readings in a row
- PASS: Every pump run 30 s or less
- PASS: no_rise alert after 4 pulses
- PASS: No watering after the fault

**Scenario 5: Low battery 3.35 V, 6 h**

- PASS: Pump never runs
- PASS: low_battery alert raised
- PASS: Sleeps 1 h between wakes

**Scenario 6: Daily limit 0 mL, dry start, 3 h**

- PASS: Pump never runs
- PASS: Logs "watering off"

**Scenario 7: Power-on restart after a no_rise fault (resets at 1.5 h and 11 h), 12 h**

- PASS: no_rise alert after 4 pulses
- PASS: Power-on reset restores 160 mL and the latched fault from flash
- PASS: First state after the reset: fault_no_rise True, water_ml_today 160
- PASS: No pump run after either reset
- PASS: Reset on the next day: day total back to 0 mL, fault still latched

## Not simulated

- DHT11 timing: the model has no DHT11, so air readings are "n/a" (the sensor reads are skipped, as on a unit without one).
- Real Wi-Fi, TLS and the cloud broker: Wi-Fi connects after 1.2 s and MQTT always succeeds; publishes are recorded to the telemetry file.
- Deep-sleep current and battery discharge: the battery voltage is fixed per scenario.
- Awake times are virtual: they come from the firmware's own [POWER] lines on the simulated clock (sensor settle and ADC averaging,
  Wi-Fi 1.2 s, MQTT 1.5 s listen window). A wake that waters also includes its 60 s soaks spent in light sleep, hence the maximum
  of about 4 min. The Wokwi runs of Nov 15 (v0.4.1) and Nov 29 (v0.4.4) both measured about 4.2 to 9.0 s for ordinary wakes.

Files per scenario: sN_serial.log (firmware serial output with simulated time), sN_telemetry.jsonl (every MQTT publish),
sN_trace.csv (model state every 5 s), sN_pump_events.csv (exact pump on/off), sN_scope.png (scope view).
