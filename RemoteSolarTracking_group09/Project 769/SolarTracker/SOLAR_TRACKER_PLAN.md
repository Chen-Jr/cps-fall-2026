# Solar Tracking System - Development & Execution Plan

**Target MCU:** Arduino Nano 33 BLE Sense (nRF52840, 3.3V Logic)  
**Actuators:** 2× **MG90S** servos (2.0 kg·cm @ 4.8 V, 0.11 s/60° @ 4.8 V), each limited to **0–180°**. Tilt servo: 1:1 gearbox. Yaw servo (base): 1:2 gearbox → **0–360° panel yaw**. 5V rail from the BQ25185 board boost, with 470–1000 µF buffer capacitor  
**Sensors / Peripherals (Rev 2):**
- LSM9DS1 IMU (on BLE33, **moves with the panel**)
- RTC: **DS3231 (I2C 0x68) or DS1302 (3-wire)**, auto-detected
- Power monitor: **INA260 (Adafruit, I2C 0x40)** – bus voltage, current, power
- Charger: **Adafruit BQ25185 USB / DC / Solar Charger with 5V Boost** – 1S Li-ion charge + 5V boost; status LEDs and BAT pin (status-pin availability unconfirmed)
- Light: **AS7343 (Adafruit, 14 channels)** + APDS9960 (onboard, existing)
- HTS221/HS3003 (Temperature)  
**Host / SBC:** Raspberry Pi 4 (BLE GATT Client)  

---

## Progress Tracker

- [x] **Phase 1: Project Skeleton & Non-Blocking Scheduler Core** *(Completed)*
  - [x] Define shared data types, coordinate frames, and state enums ([Types.h](file:///d:/Program/GA%20program/Project%20769/SolarTracker/Types.h))
  - [x] Centralize hardware pinouts, time intervals, sensor addresses, and geographic coordinates ([Config.h](file:///d:/Program/GA%20program/Project%20769/SolarTracker/Config.h))
  - [x] Implement lightweight, non-blocking `millis()` task scheduler ([TaskScheduler.h](file:///d:/Program/GA%20program/Project%20769/SolarTracker/TaskScheduler.h) / [TaskScheduler.cpp](file:///d:/Program/GA%20program/Project%20769/SolarTracker/TaskScheduler.cpp))
  - [x] Hardware Watchdog Timer (nRF52840 WDT) with reset tracking ([Watchdog.h](file:///d:/Program/GA%20program/Project%20769/SolarTracker/Watchdog.h) / [Watchdog.cpp](file:///d:/Program/GA%20program/Project%20769/SolarTracker/Watchdog.cpp))
  - [x] I2C error detection, bus lockup clock-clearing recovery & scanner ([I2CManager.h](file:///d:/Program/GA%20program/Project%20769/SolarTracker/I2CManager.h) / [I2CManager.cpp](file:///d:/Program/GA%20program/Project%20769/SolarTracker/I2CManager.cpp))
  - [x] Create main orchestration sketch ([SolarTracker.ino](file:///d:/Program/GA%20program/Project%20769/SolarTracker/SolarTracker.ino))
- [x] **Phase 2: RTC & Astronomical Sun-Path Calculation Engine** *(Completed)*
  - [x] DS3231 driver wrapper with time-sync utilities ([RTCModule.h](file:///d:/Program/GA%20program/Project%20769/SolarTracker/RTCModule.h) / [RTCModule.cpp](file:///d:/Program/GA%20program/Project%20769/SolarTracker/RTCModule.cpp))
  - [x] Solar position algorithm (Azimuth & Elevation/Zenith from UTC & Lat/Lon) with automatic North America Daylight Saving Time (`ENABLE_AUTO_DST = true`, `UTC-5` EST ↔ `UTC-4` EDT) ([SunTracker.h](file:///d:/Program/GA%20program/Project%20769/SolarTracker/SunTracker.h) / [SunTracker.cpp](file:///d:/Program/GA%20program/Project%20769/SolarTracker/SunTracker.cpp))
  - [x] Day/Night detection and night-stow parking logic
- [x] **Phase 3: Sensor Drivers & Abstraction Interfaces** *(Completed)*
  - [x] LSM9DS1 IMU driver for solar panel pitch/roll attitude feedback ([IMUModule.h](file:///d:/Program/GA%20program/Project%20769/SolarTracker/IMUModule.h) / [IMUModule.cpp](file:///d:/Program/GA%20program/Project%20769/SolarTracker/IMUModule.cpp))
  - [x] APDS9960 Ambient light driver with modular hooks for optional UV sensors / photodiodes ([LightModule.h](file:///d:/Program/GA%20program/Project%20769/SolarTracker/LightModule.h) / [LightModule.cpp](file:///d:/Program/GA%20program/Project%20769/SolarTracker/LightModule.cpp))
  - [x] HTS221/HS3003 Temperature & Humidity driver ([TempModule.h](file:///d:/Program/GA%20program/Project%20769/SolarTracker/TempModule.h) / [TempModule.cpp](file:///d:/Program/GA%20program/Project%20769/SolarTracker/TempModule.cpp))
  - [x] *Reserved Hook:* Filter system integration points (`setFilterHook`) ready for noise filtering in IMU, light, and temperature modules
- [x] **Phase 4: Slew-Rate Limited Servo Control** *(Completed)*
  - [x] Dual-axis MG90S driver ([ServoController.h](file:///d:/Program/GA%20program/Project%20769/SolarTracker/ServoController.h) / [ServoController.cpp](file:///d:/Program/GA%20program/Project%20769/SolarTracker/ServoController.cpp)) with direct `#include <Servo.h>` (`Servo 1.3.0`)
  - [x] Angle clamping (`0–180°`, `544–2400 µs`), software endstops, and smooth slew-rate limiting (`25°/s`)
  - [x] Active hold after sequenced moves (`HOLD_BOTH_AFTER_MOVE = true`, `AUTO_DETACH_ENABLED = false` so panel weight never overcomes gearbox friction while awake), plus explicit `OUTPUT` + `LOW` (`0 V`) clamp on `detach()` (sleep / boot / compass sweep) to eliminate backfeed and EMI noise pickup
- [x] **Phase 5: Hybrid Tracking & Thermal Derating Control Engine** *(Completed)*
  - [x] Primary tracking: Target sun azimuth & elevation from astronomical calculations ([TrackingController.h](file:///d:/Program/GA%20program/Project%20769/SolarTracker/TrackingController.h) / [TrackingController.cpp](file:///d:/Program/GA%20program/Project%20769/SolarTracker/TrackingController.cpp))
  - [x] Secondary fine-tuning: Differential light/UV feedback
  - [x] Thermal derating: Temperature thresholding ($\ge 35^\circ\text{C}$, `Config::Tracking::TEMP_DERATE_THRESHOLD_C`) to adjust tilt and prevent overheating
  - [x] Closed-loop IMU verification: Ensure physical panel orientation matches demanded angles (unwrapped `0–180°` support for `IMU_MOUNT_Y_DOWN_Z_FRONT`)
  - [x] Latched **Maintenance Park** (`setParkOverride()`): holds panel parked even during daytime until explicitly resumed by the user (with confirmation dialog on the Web View)
- [x] **Phase 6: BLE GATT Server Foundation (Raspberry Pi 4 Interface)** *(Completed)*
  - [x] BLE Peripheral service & characteristic definitions ([BLEComm.h](file:///d:/Program/GA%20program/Project%20769/SolarTracker/BLEComm.h) / [BLEComm.cpp](file:///d:/Program/GA%20program/Project%20769/SolarTracker/BLEComm.cpp))
  - [x] Packed binary telemetry stream (`BLETelemetryPacket`: Angles, Sun, IMU, Temp, Lux, Voltage, Mode, Errors)
  - [x] Command reception (Manual overrides, Mode switching, Calibrations) & RTC Time Sync
  - [x] Companion Raspberry Pi 4 Python BLE Client script ([pi_ble_client.py](file:///d:/Program/GA%20program/Project%20769/SolarTracker/pi_ble_client.py))
- [x] **Phase 7: Rev 2 Hardware Drivers** *(Code complete, needs bench test in Phase 10)*
  - [x] RTC dual backend in one class ([RTCModule.h](file:///d:/Program/GA%20program/Project%20769/SolarTracker/RTCModule.h) / [RTCModule.cpp](file:///d:/Program/GA%20program/Project%20769/SolarTracker/RTCModule.cpp)): DS3231 (I2C) + DS1302 (bit-banged 3-wire); boot-time auto-detect (I2C 0x68 first, else DS1302 RAM read/write presence test). Public API unchanged. DS1302 pins: CE=D4, IO=D5, SCLK=D6; DS3231 alarm pin reserved on D2
  - [x] `PowerModule` ([PowerModule.h](file:///d:/Program/GA%20program/Project%20769/SolarTracker/PowerModule.h)): INA260 bus voltage, current, power; ID check at boot; shutdown/wake hooks for Phase 9
  - [x] `BatteryMonitor` ([BatteryMonitor.h](file:///d:/Program/GA%20program/Project%20769/SolarTracker/BatteryMonitor.h)): BAT pin through a **100 k / 100 k divider + ~100 nF cap** into A3 (lower impedance than the earlier 220 k idea, so the nRF52840 ADC reads accurately; ~21 µA drain). Low (3.50 V) / critical (3.30 V) thresholds. Charging is **inferred** from panel power + battery voltage (heuristic)
  - [x] `SpectralModule` ([SpectralModule.h](file:///d:/Program/GA%20program/Project%20769/SolarTracker/SpectralModule.h)): all 14 AS7343 channels as raw counts, auto-gain with gain stored per frame. Needs the **Adafruit AS7343** library (+ BusIO). The library read blocks ~150 ms, so it is skipped while servos move
  - [x] APDS9960 (onboard) left unchanged in [LightModule](file:///d:/Program/GA%20program/Project%20769/SolarTracker/LightModule.h)
  - [x] **Light micro-adjustment removed from the main loop**: logic kept in `TrackingController`; `Config::Features::ENABLE_LIGHT_MICROADJUST = false` disables it by default (still switchable at runtime via the existing BLE command)
  - [x] BLE: telemetry now 79 B Rev 3 (adds panel V/I/P + status bits + Edge Impulse v1.0.2 `mlPredictedClass` + 5 float `mlScores`); Spectrum characteristic (32 B Rev 2 with `flickerHz`, UUID …0004); [pi_ble_client.py](file:///d:/Program/GA%20program/Project%20769/SolarTracker/pi_ble_client.py) and `Pi camera/solar_tracker/protocol.py` updated
  - [x] **Edge Impulse ML Classifier (`p769_inferencing` v1.0.2)** integrated in [MLModule.h](file:///d:/Program/GA%20program/Project%20769/SolarTracker/MLModule.h) / [MLModule.cpp](file:///d:/Program/GA%20program/Project%20769/SolarTracker/MLModule.cpp): consumes 28 raw sensor features (`APDS-9960` + `AS7343` 14-ch/Flicker + `INA260` + `BQ25185` + `HS3003`) and outputs 5 classes (`Artificial light`, `Indoor`, `No light`, `Overcast`, `Sun`). `Overcast` (low light) triggers power saving (2x wider kinematics deadband + 90% floor / 3.3h extended step-hold), while `Sun` triggers normal precision tracking; transitions between `Overcast` and `Sun` on 15-min wake checks trigger an immediate replan
- [x] **Phase 8: Kinematics & Singularity-Safe Tracking** *(Code complete, needs bench test in Phase 10; see sections below)*
  - [x] Axis mapping ([Kinematics.h](file:///d:/Program/GA%20program/Project%20769/SolarTracker/Kinematics.h) / [Kinematics.cpp](file:///d:/Program/GA%20program/Project%20769/SolarTracker/Kinematics.cpp), constants in `Config::Kin`): tilt servo = tilt angle 1:1 (0–180°); yaw servo = panel yaw / 2 (0–360° → 0–180°). Panel yaw uses the sun-azimuth convention (clockwise from North); seam (servo 0/180) at **North** by default (`YAW_SERVO0_PANEL_DEG`)
  - [x] Dual-branch (flip) solver: `(yaw, e)` ≡ `(yaw+180°, 180°−e)`; branch chosen by cost (servo travel + seam/limit penalties + hysteresis)
  - [x] Hard-stop-aware yaw path: yaw kept unwrapped in `[0, 360)` from the seam, plain subtraction (no modulo shortest path), so the servo is never driven through the 360°→0° stop
  - [x] DLS (damped least squares): `σ_min = |cos e|`, adaptive `λ²`; Jacobian columns are orthogonal so it reduces to per-axis gains `cos²e/(cos²e+λ²)` (yaw) and `1/(1+λ²)` (tilt). *Applied on the model/servo state; the IMU is still used only for verification until the mounting offset is calibrated in Phase 10*
  - [x] Path offset (keyhole cap: panel elevation ≤ 85°), dead zone (≥ 2° yaw) that widens near vertical and on low battery
  - [x] Nighttime reset via the long way (park = servo 90° = panel yaw 180°, tilt 0°; servo slews linearly, never through the 360° stop)
  - [ ] *Not done:* lead offset (aim half a step ahead) → belongs to the Phase 9 `HoldPlanner`; IMU-measured-normal feedback in the DLS loop (needs Phase 10 calibration)
- [x] **Phase 9: Step-and-Hold Low-Power Scheduler** *(Code complete, **disabled by default**, needs bench test in Phase 10; see Low-Power Strategy)*
  - [x] `HoldPlanner` ([HoldPlanner.h](file:///d:/Program/GA%20program/Project%20769/SolarTracker/HoldPlanner.h) / [HoldPlanner.cpp](file:///d:/Program/GA%20program/Project%20769/SolarTracker/HoldPlanner.cpp)): searches the sun model forward for the longest hold `T` (5 min steps, cap 2 h; 3.3 h in low-battery mode) where the mid-hold target stays within `θ = acos(floor)` of the sun at both ends; floor 95 % (90 % when the battery is low). Target = sun at mid-hold, so the panel leads the sun (this is the lead offset deferred from Phase 8). Night: finds the next sunrise (capped at 6 h so it re-checks)
  - [x] State machine ([StepHold.h](file:///d:/Program/GA%20program/Project%20769/SolarTracker/StepHold.h) / [StepHold.cpp](file:///d:/Program/GA%20program/Project%20769/SolarTracker/StepHold.cpp)): wake → settle → plan → move (via the Phase 8 kinematics) → settle → BLE window → sleep. Critical battery: park and sleep 30 min, battery re-checked on every wake
  - [x] Wake source: DS3231 Alarm 1 on D2 (`RTCModule::setAlarm()` / `clearAlarm()`, daily time-of-day match) **plus** a `millis()` deadline, whichever comes first. DS1302 (no alarm) uses the `millis()` deadline and re-reads the RTC on wake. A stuck-LOW alarm pin is ignored for the first 10 s of sleep
  - [x] Thermal derate shares the budget: usable half-sweep `√(θ² − d²)`, `d` capped at 10°, shortens the hold so the floor still holds
  - [x] Power-down during sleep: servos detached, INA260 shutdown, AS7343 off, LSM9DS1 and APDS9960 powered down, BLE advertising off. Optional servo-rail power gate pin `Config::Pins::SERVO_POWER_EN_PIN` (255 = not fitted). BLE advertises only after each wake/move (60 s window, stays up while a Pi is connected)
  - [x] Watchdog policy: the nRF WDT cannot be stopped, so sleep is 1 s slices with a kick between them (WDT timeout 5 s)
  - [x] Enable at runtime with BLE command `0x07 [0/1]` or set `Config::Features::ENABLE_STEP_HOLD = true`. While a USB terminal is open the board stays awake (`STAY_AWAKE_WHILE_USB`)
  - [ ] *Phase 10 to confirm:* real sleep current (mbed idle sleep vs. USB/BLE keeping the SoC out of deep sleep), whether the BQ25185 5V boost needs a load switch, DS3231 alarm wake on the bench, IMU post-move verify (`IMU_VERIFY_ENABLED`, needs the mounting-offset calibration first)
- [x] **Phase 9b: Sequenced Servos, Startup Homing & 15-Min Position Check** *(Steps 1–5 complete; ready for Phase 10 bench test)*
  - [x] **Step 1 — Rev2 IMU support**: added `Arduino_BMI270_BMM150` (Rev2, default `NANO33BLE_SENSE_REV = 2`) alongside `Arduino_LSM9DS1` (Rev1) in [IMUModule.h](file:///d:/Program/GA%20program/Project%20769/SolarTracker/IMUModule.h) / [IMUModule.cpp](file:///d:/Program/GA%20program/Project%20769/SolarTracker/IMUModule.cpp), plus instant accelerometer seeding (`m_seedFromAccel`) on boot/wake so tilt readings do not lag behind the complementary filter
  - [x] **Step 2 — Sequenced servos**: Servo 1 (yaw, D9) always starts and completes first (`PHASE_YAW_FIRST`); Servo 2 (tilt, D10) starts only after Servo 1 finishes (error < 0.1° or `YAW_PHASE_TIMEOUT_MS` safety cap) in [ServoController.h](file:///d:/Program/GA%20program/Project%20769/SolarTracker/ServoController.h) / [ServoController.cpp](file:///d:/Program/GA%20program/Project%20769/SolarTracker/ServoController.cpp). Servo 2 remains detached while Servo 1 moves so both servos never draw simultaneous inrush current on the shared 5V booster rail
  - [x] **Step 3 — 15-minute check wake (`HoldPlanner` + `PositionGuard` + `StepHold`)**:
    - `HoldPlanner` ([HoldPlanner.h](file:///d:/Program/GA%20program/Project%20769/SolarTracker/HoldPlanner.h) / [HoldPlanner.cpp](file:///d:/Program/GA%20program/Project%20769/SolarTracker/HoldPlanner.cpp)): `nextWake()` schedules `min(15-min check, plan deadline)` (day 15 min, night 60 min + 15 min pre-sunrise check); `evaluateCheck()` compares measured IMU pitch vs last recorded tilt vs current target (`CHECK_OK`, `CHECK_REASSERT`, `CHECK_MOVE_TO_TARGET`); `needsReplan()` triggers early replan if thermal derate or battery state changes
    - `PositionGuard` ([PositionGuard.h](file:///d:/Program/GA%20program/Project%20769/SolarTracker/PositionGuard.h) / [PositionGuard.cpp](file:///d:/Program/GA%20program/Project%20769/SolarTracker/PositionGuard.cpp)): stores RAM record of last settled `(panServoDeg, tiltServoDeg, imuPitchDeg, timestampMs)` before sleep and evaluates drift on wake
    - `StepHold` ([StepHold.h](file:///d:/Program/GA%20program/Project%20769/SolarTracker/StepHold.h) / [StepHold.cpp](file:///d:/Program/GA%20program/Project%20769/SolarTracker/StepHold.cpp)): records pose in `SH_SETTLE`, arms RTC alarm for `nextWake`, wakes into `SH_CHECK_WAKE` every 15 min, and either goes straight back to sleep (`CHECK_OK`) or re-asserts Servo 1 then Servo 2 (`CHECK_REASSERT` / `CHECK_MOVE_TO_TARGET`) and sets `ERR_POSITION_DRIFT`
  - [x] **Step 4 — Persist last commanded position in flash** ([FlashStore.h](file:///d:/Program/GA%20program/Project%20769/SolarTracker/FlashStore.h) / [FlashStore.cpp](file:///d:/Program/GA%20program/Project%20769/SolarTracker/FlashStore.cpp)): 64-byte CRC-32 records across 64 rotating wear-leveled slots in the last 4 KB nRF52840 flash sector (`mbed::FlashIAP`). Persists `(panServoDeg, tiltServoDeg)` after every completed move (delta >= 1°) and restores on reboot without jumping servos
  - [x] **Step 5 — Startup homing / compass yaw commissioning** ([PositionGuard.cpp](file:///d:/Program/GA%20program/Project%20769/SolarTracker/PositionGuard.cpp) `runCommissioning()`, triggered via Serial `home`, BLE cmd `0x08`, or optional first-boot flag): matches the hardware mount (`+Y` pointing down = panel vertical `0°`, `+Z` out front face, `+X` along tilt hinge), starts with a **gear-safe 2.5° tilt probe** (aborts immediately if `< 0.4°` motion is detected), steps incrementally to vertical (`0°`), runs a detached-servo compass yaw sweep (`15°..165°`) with Kåsa `X–Z` hard-iron circle fit + Toronto declination (`-10.5°`), moves to East/vertical home, saves calibration (`tiltDirSign`, `tiltOffsetDeg`, `yawServo0PanelDeg`) to `FlashStore`, and applies & restores them immediately on commissioning and reboot
  - [ ] Nightly home position decision: East/vertical (sunrise-ready) vs flat (lower wind load) — see notes below
  - [x] Park-tilt comment in [Config.h](file:///d:/Program/GA%20program/Project%20769/SolarTracker/Config.h) updated for the Phase 8 convention (tilt 0° = panel normal at the horizon = panel **vertical**, tilt 90° = panel **flat**)

- [ ] **Phase 10: Hardware Validation & System Integration**
  - [ ] Verification on bench with 18650 battery, BQ25185 charger, 5V boost, and capacitor rail
  - [ ] Servo inrush test and non-blocking timing validation
  - [ ] IMU mounting-offset calibration (BLE33 sits on the panel edge, not at the pivot)
  - [ ] Verify each singularity case below on the bench

- [x] **Phase 11: Fixed-Path Demonstration & 3-Singularity Avoidance Test Mode** ([DemoRunner.h](file:///d:/Program/GA%20program/Project%20769/SolarTracker/DemoRunner.h) / [DemoRunner.cpp](file:///d:/Program/GA%20program/Project%20769/SolarTracker/DemoRunner.cpp))
  - [x] Uses the exact same architecture, sensor pipeline, Edge Impulse v1.0.2 ML inference (`p769_inferencing`), sequenced servos (`Servo 1 Yaw first -> Servo 2 Tilt second`), and BLE Rev 3 telemetry + spectral transfer to the Raspberry Pi
  - [x] Pauses normal sun tracking and normal `StepHold` while active (`TRACKING_MODE_DEMO = 8`); restores normal operation immediately when stopped
  - [x] Follows a fixed 5-waypoint trajectory demonstrating all **3 singularity avoidance mechanisms** (`WP1 Morning East` -> `15s sleep` -> `WP2 Singularity #3 Zenith Keyhole Clamp (89°->85° + DLS)` -> `15s sleep` -> `WP3 Singularity #1 Dual-Branch Flip (Az=10° -> Yaw=190°, Tilt=115°)` -> `15s sleep` -> `WP4 Afternoon West (Az=260°)` -> `15s sleep` -> `WP5 Singularity #2 Long-Way Unwrapped Night Reset (260°->180°->90° East/Vertical)` -> `60s night sleep` -> repeat)
  - [x] Triggerable via Web Interface Start/Stop buttons (`CMD_DEMO_MODE = 0x09`), USB Serial (`demo on` / `demo off`), or direct function call (`g_demoRunner.start()` / `g_demoRunner.stop()`)
  - [x] Added Web Interface **RTC Date & Time Setup** (`<input type="datetime-local">` + "Update RTC to Input Time" + "Sync Current PC Time" writing `CHAR_TIMESYNC_UUID`) and **Maintenance Park** confirmation toggle (`PARKED_NIGHT` hold)
  - [x] Built standalone **PC-Side Web View Console** in `Web view/` ([index.html](file:///d:/Program/GA%20program/Project%20769/Web%20view/index.html), [client.js](file:///d:/Program/GA%20program/Project%20769/Web%20view/client.js), [pc_server.py](file:///d:/Program/GA%20program/Project%20769/Web%20view/pc_server.py), [start_webview.bat](file:///d:/Program/GA%20program/Project%20769/Web%20view/start_webview.bat)): 4-zone dashboard (Top connection/controls + auto open-port/host search, Left live WebRTC Pi camera + Phase 11 sky-dome visualizer, Right telemetry with switch buttons for **Bar Chart / Box Plot / Histogram / Time Series / 14-Ch Spectrum**, Bottom live log + local PC disk save into `Web view\saved_data\`)

---

## Kinematics Model

| Axis | Servo range | Gear | Panel range | Resolution (1° servo) |
|---|---|---|---|---|
| Tilt (pitch/roll) | 0–180° | 1:1 | 0–180° (0° = horizon, 90° = zenith, 180° = horizon on the far side) | 1° |
| Yaw (base) | 0–180° | 1:2 | 0–360° | 2° |

- Yaw has coarser resolution (2° per servo degree) → pointing error up to ~±1–2° from the gearing alone; the dead zone must not be smaller than this.
- Speed is not a limit (60° in 0.11 s); the **slew limiter** (Phase 4) stays in place to cap inrush current and panel shake.
- Panel normal: `n(yaw, e) = [cos e·sin yaw, cos e·cos yaw, sin e]`.

## Singularities

| # | Singularity | Cause | Handling |
|---|---|---|---|
| 1 | Same pointing reachable two ways | Both ranges are wide enough: `(yaw, e)` and `(yaw+180°, 180°−e)` give the same `n` | Treat as a **resource**: pick the branch by cost (travel distance + distance to limits + seam avoidance). IMU verifies the branch actually reached (board in-plane gravity flips sign on the flipped branch) |
| 2 | Nighttime reset wrap | Yaw is a 180° servo through a 1:2 gear → hard stop at panel 360°; 360° and 0° are the same direction but **not reachable by crossing** | Path planner works in **absolute (unwrapped) yaw**, never uses modulo shortest-path. Night reset 270° → 0° travels back the long way through 180°, 90°. Seam placed where the sun never goes (north, northern hemisphere) |
| 3 | Near vertical (keyhole) | At `e → 90°` yaw has no effect on `n` (`∂n/∂yaw ∝ cos e → 0`); sun azimuth rate blows up | DLS damping + path offset + dead-zone expansion; optionally pass over zenith via the flipped branch |

## Control Algorithm

1. **Target**: sun vector `s` from SunTracker (azimuth/elevation).
2. **Path offset**:
   - *Lead offset*: aim half a step ahead of the sun so the panel moves in fewer, bigger steps with symmetric error.
   - *Keyhole offset*: when sun elevation > ~85°, clamp panel elevation to ≈85° (cos 5° = 0.996 → <0.5 % power loss), so yaw never has to spin fast.
3. **Error from IMU**: `e = s − n_imu` (the BLE33 IMU rotates with the panel, so it measures the real panel normal, not the commanded one). Apply mounting-offset rotation from calibration.
4. **DLS step**: `Δq = Jᵀ (J Jᵀ + λ² I)⁻¹ e`, where `q = [yaw, tilt]`, `J = ∂n/∂q` (3×2).
   - Adaptive damping from the smallest singular value σ_min of J: `λ² = 0` when σ_min ≥ ε, `λ² = λ²_max (1 − (σ_min/ε)²)` below it.
   - Yaw move is automatically attenuated near vertical; tilt keeps working.
5. **Dead zone / sleep**:
   - Base dead zone ≥ 2° (yaw gear resolution); *widens* as σ_min falls and when battery/INA260 power is low.
   - Sleep is now **planned** by the step-and-hold scheduler (Phase 9) rather than triggered only by small error; the dead zone still stops pointless fine corrections during a move.
6. **Limit handling**: clamp `q` to hard-stop limits; if a limit would be hit, re-evaluate the flipped branch.
7. **Safety**: IMU-vs-command mismatch beyond threshold → stop, flag error, retry once, then park.

## Low-Power Strategy: Step-and-Hold

Instead of continuous tracking, the MCU computes a target from the sun path, moves there, then sleeps until the RTC alarm.

**Efficiency vs. pointing error** (cosine law, `η = cos θ`):

| Floor η | Max error θ | Total sweep (2θ) | Hold time (sun ≈ 15°/h) | Average η over hold (sin θ/θ) |
|---|---|---|---|---|
| 98 % | 11.5° | 23° | ~1.5 h | 99.4 % |
| **95 %** | **18.2°** | **36.4°** | **~2.4 h** | **98.3 %** |
| 90 % | 25.8° | 51.6° | ~3.4 h | 96.6 % |

- **Profile:** panel *leads* the sun so efficiency runs floor → 100 % → floor over the hold (your 90→100→90). Target = sun position at the middle of the hold.
- **Recommended threshold: 95 % by default, 90 % in low-battery mode.** Reason: a move costs about 1 J (MG90S ~0.2–0.5 A at 5 V for ~0.5 s) while 1 % of a 2.5 W panel is ~90 J/hour, so energy cost of moving is not the limit. The real limits are yaw resolution (2°), servo wear/detached-panel drift, and wake overhead; 95 % keeps ~98 % average and a hold of ~2 h. 90 % loses another ~1.7 % average for little extra saving. Make it a `Config.h` constant.
- **Hold time is computed, not fixed**: the sun's angular rate varies with time of day, season and elevation. Search the sun model forward for the longest `T` where the angle to the target stays ≤ θ at both start and end. Cap `T` (e.g. ≤ 90–120 min) for cloud/temperature/safety checks.
- **Thermal derate**: if panel temp ≥ threshold, add a tilt-away offset `d`. Share the budget: usable half-sweep ≈ `√(θ² − d²)` so hold time shortens and the floor still holds. Cap `d` (e.g. ≤ 10°). Temperature is sampled at each wake.
- **Wake:** DS3231 alarm pin (open-drain, needs pull-up) → GPIO interrupt. DS1302 has no alarm → use the nRF52840 low-power timer and read the DS1302 on wake. Re-read the time, recompute the target, repeat. Night: stow, then sleep until a sunrise alarm.
- **Risks to check:** a detached servo holds the panel only by gear friction (wind may move it; consider keeping the PWM attached on a short check at each wake); the Nano 33 BLE Sense board idles at about mA level, not µA, so measure sleep current; the 5V boost on the BQ25185 board may not be switchable → check its quiescent current and consider a load switch for the servo rail.

## Position Assurance & Homing (Phase 9b design)

**Key facts that shape the design**
- A hobby servo is an **absolute-position** device: commanding an angle always drives it there, whatever disturbed it while it was detached. So "correcting" is just re-attaching and re-commanding the target. The risk is the **jump on attach** (it moves at full speed, bypassing the slew limiter, with inrush) and a **reboot**, which today re-attaches at the park angle.
- The IMU accelerometer sees **tilt only**. Rotating about the vertical axis (yaw) does not change gravity in the board frame, so **yaw cannot be measured by the IMU**. The magnetometer can give a coarse heading but is disturbed by the servos, battery current and steel; use it only as a plausibility check (±15–20°).
- Tilt calibration is fully automatic. Yaw home needs a physical reference.

**Sequenced servos (yaw, then tilt)** — good idea. Peak current halves, the cap-droop deficit drops from ~0.9 A to ~0.45 A. Cost is time only: worst case ~3.6 s per axis at 25°/s, a few moves per day. Rules: tilt waits until yaw error < 0.1° or a timeout (so continuous mode cannot starve it); tilt is not attached until its turn; both detach after the idle timeout. Check cable / panel clearance when yaw rotates while the panel is tilted. For a *flat* night stow tilt should go first (reduces wind load while rotating).

**Commissioning (first start, no valid flash record)**
1. Assembly step: command servos to (yaw servo 45°, tilt servo 0°) *before* fitting the horns, so mechanical East / vertical = servo home. This is what makes yaw homing possible without a sensor.
2. IMU at rest: read gravity. Step the tilt servo (e.g. 0 / 45 / 90°, small steps first so a wrong sign cannot slam): fit direction, offset, linearity and which board axis is the panel normal (at tilt 90° gravity is along the normal). Reject if residual > 3°.
3. Yaw (compass sweep, panel **vertical**, tilt servo 0°): rotating about the vertical axis is exactly a flat compass rotation, so no tilt compensation is needed. Detach the servos for each reading (no motor current), sweep the yaw servo about 5°…175° (not the hard-stop ends) in ~10 steps, average ~20 samples per step. Fit a circle to the two horizontal-plane components: the centre is the hard-iron offset, the radius is the horizontal field (~18 µT in Toronto, inclination ~72°), the angle where the panel normal lines up with the field is magnetic North. Then `true yaw = magnetic yaw + declination` (Toronto ≈ −10.5°, a `Config::Location` constant to update per site). The fit also gives the rotation direction and the real gear ratio (expect ≈ 2.0).
   - **Quality gates** (else fall back to the assembly alignment and raise a COMPASS_UNRELIABLE flag): circle residual < 15 %, radius 8–30 µT, ratio 1.8–2.2, dip angle (angle between gravity and field) constant within ±5° over the sweep. The dip check also catches wrong BMI270/BMM150 axis mapping on Rev2.
   - **Accuracy**: expect about ±5–15°. A yaw error δ costs only about δ·cos(elevation) of pointing error: 10° at 60° elevation is ~5° (−0.4 %), at 20° elevation ~9° (−1.3 %). Good enough for homing; trim later with the optional daytime sun-peak scan.
   - Do this outdoors away from steel; the yaw-servo magnet is fixed in the world frame and shifts the apparent North a little, which is why the result is a coarse home, not a precise angle.
   - Sweeping ~340° of panel yaw: check that cables do not wrap.
   - The mechanical zero then becomes a **runtime calibration value** (`YAW_SERVO0_PANEL_DEG` today is a constant) and the seam position must be re-checked against the sun path.
4. Save calibration + home (yaw 90° panel, tilt 0°) in flash with a CRC and version, then go to the target or sleep.
   - Optional **daily yaw plausibility check**: at night in the home pose, compare the magnetometer vector with the vector stored at commissioning in the same pose. It is a differential measurement (hard iron cancels), so it can detect a slipped horn to about ±3–5°.

**15-minute check wake** (separate from the plan wake, which stays ≤ 2 h)

| Measured tilt vs last recorded | Last recorded vs current target | Action |
|---|---|---|
| differs > 3° | any | Disturbed (wind / slip / reset): count the event, re-assert to target (yaw first), re-measure, record |
| matches | differs > dead zone | Normal plan move (sequenced), record |
| matches | matches | Nothing, sleep |

- Threshold 3° because IMU accuracy and vibration are about ±1–2°. After a disturbance also re-assert yaw (it cannot be measured, but it is cheap).
- The RTC alarm is armed for `min(next 15 min tick, plan deadline)`; BLE is off at check wakes (optional ~10 s window).
- **Cost** (assumed numbers, measure on the bench): awake ≈ 40 mA at 5 V for ~3 s every 15 min → ≈ 0.13 mA average, ≈ 3 mAh/day on a ~3.4 Ah cell (< 0.1 %). A correction move ≈ 1 J per axis.
- **Benefit**: a single wrong 15-minute window costs at most ≈ 2.5 W × 0.25 h ≈ 0.6 Wh (≈ 5 % of a ~12 Wh day), and the check also catches a servo that slipped on its horn (tilt only).

**Home position at night: East / vertical** — good for sunrise (sun rises near East, panel already facing it, almost no morning move). Downside: a vertical panel is the biggest sail in the wind. A flat stow (tilt 90°) has the lowest wind load but needs a long tilt move at dawn. Make it a config choice; decide after the wind exposure of the site is known. (Correction to the Phase 8 note: tilt servo 0° is panel **vertical** facing the yaw direction, not flat.)

**Where the 15-min check lives**

`HoldPlanner` stays pure math (no hardware, testable offline with the Python sim like Phase 9). The check is split in three:

| Layer | Owns | New API (proposed) |
|---|---|---|
| `HoldPlanner` (pure) | *When* to wake and *what the decision is* | `nextWake(...)` → `{sleepSec, kind = CHECK or PLAN}`; `evaluateCheck(measuredElev, recordedElev, targetElev, imuValid)` → `OK / REASSERT / FAULT`; `needsReplan(plan, derateNow, lowBattNow, criticalNow)` |
| `PositionGuard` (new, hardware) | IMU tilt average, flash record of the last commanded pose (CRC, rotating slots), reboot recovery, commissioning, compass | `readTilt()`, `recordPose()`, `lastPose()`, `commission()` |
| `StepHold` (state machine) | Running it | new short path `SLEEP → CHECK_WAKE → (OK → SLEEP \| REASSERT → MOVING → SETTLE → record → SLEEP)` |

- **Schedule**: the next wake is `min(next 15-min tick, plan deadline)`, so the plan hold (≤ 2 h, efficiency vs servo wear) and the check cadence (assurance) stay independent. Aligning ticks to the RTC quarter hour keeps the cadence across resets. Night: 60 min cadence plus one check ~15 min before sunrise so the first move starts from a verified home. Re-arm the single DS3231 alarm on every wake.
- **Not recommended**: planning every 15 min instead (96 moves/day). It gains almost nothing in efficiency and adds servo wear.
- **Early re-plan**: a check wake also reads temperature and battery (cheap). Only a *change of state* (derate on/off, low-battery on/off, critical) forces a re-plan before the deadline, so the target is not moved without a reason.
- **Faults**: still wrong after one re-assert → park, set the error flag, try again at the next check (the same retry-then-park rule as Phase 9).

**Diagram review notes (November 2026)**
- 100k on the TPS22918 ON pin: power diagram = pull-up to 3V3, signal diagram = "100k to GND". Inconsistent; TPS22918 is ignored for now.
- With JP1 closed, never drive D7 LOW (QOD discharge would load the rail). The firmware never touches D7.
- The Nano `VIN` and the servos share the 5 V rail, which is why the sequenced start and 1000 µF + 22 µF matter.

## Why This Solution

- **DLS instead of a plain inverse / closed form**: near vertical, `J⁻¹` explodes → huge yaw commands, jitter, stall current on a 5 V rail with a small battery. DLS trades a tiny, bounded tracking error for smooth, bounded motion, and works the same way at every singularity without special-casing.
- **IMU in the loop**: the IMU is on the panel, so DLS acts on the *measured* orientation. This also catches servo backlash, gear slop (1:2 yaw), and stalls that open-loop angles can't see.
- **Path offset**: removes the singular point from the path itself for almost no power loss – cheapest fix.
- **Step-and-hold**: servos, boost converter and sensors are off most of the time; with a 95 % floor the panel still averages ~98 % of ideal output.
- **Unwrapped hard-stop-aware yaw planner**: the 180° servo cannot cross 360°/0°; shortest-angle logic would drive into the hard stop.
- **Light micro-adjustment dropped**: astronomical + IMU control is accurate enough; the micro-adjust adds motion/energy cost. Function stays for later use (e.g., ML-based shade handling).

## Open Items / Risks

- **BQ25185 board**: it includes the 5V boost (earlier note that it had none was wrong). Status pins unconfirmed; battery voltage is read from the BAT pin via a divider. Confirm boost behavior at low battery and its quiescent draw.
- **I2C addresses**: AS7343 and APDS9960 both use 0x39. Onboard APDS9960 is on `Wire1` (Nano 33 BLE Sense Rev 1), so external AS7343 on `Wire` is fine; confirm board revision.
- **DS1302** is not I2C (needs 3 GPIO) and is far less accurate than DS3231 (no temperature compensation) → periodic Pi/BLE time sync.
- **Magnetometer yaw** is disturbed by servos/motors; prefer accelerometer branch check and use magnetometer only as a coarse yaw check.
- IMU is at the panel edge (see CAD); calibrate offset rotation.

---

## Phase 11: Fixed-Path Demonstration & 3-Singularity Avoidance Diagram

Phase 11 (`DemoRunner` in [DemoRunner.h](file:///d:/Program/GA%20program/Project%20769/SolarTracker/DemoRunner.h) / [DemoRunner.cpp](file:///d:/Program/GA%20program/Project%20769/SolarTracker/DemoRunner.cpp)) runs inside the main firmware while pausing normal astronomical tracking and `StepHold`. All sensor acquisitions, Edge Impulse ML classifications (`Artificial light`, `Indoor`, `No light`, `Overcast`, `Sun`), FlashStore persistence, and BLE Rev 3 telemetry packets continue reporting to the Raspberry Pi at normal cadence.

### Fixed-Path State Machine & Timing Diagram

```
[ACTIVE: Start Demo (Web UI / BLE 0x09 / Serial 'demo on')]
   │
   ▼
┌────────────────────────────────────────────────────────────────────────────┐
│ WP1: Morning Acquisition (East-Southeast)                                  │
│  • Input Sky Target: Az = 100.0°, El = 30.0°                               │
│  • Kinematics Solution: Branch 0 (Normal) -> Panel Yaw=100° (S1=50°),      │
│                         Panel Tilt=30° (S2=30°)                            │
│  • Move 1: Servo 1 (Yaw D9) moves to 50.0° while Servo 2 stays detached    │
│  • Move 2: Servo 2 (Tilt D10) moves to 30.0° after Servo 1 settles         │
│  • Detach both servos -> Sleep / Hold 15 s (BLE & ML continue running)     │
└────────────────────────────────────┬───────────────────────────────────────┘
                                     ▼
┌────────────────────────────────────────────────────────────────────────────┐
│ WP2: Singularity #3 Avoidance — Near-Vertical Zenith Keyhole               │
│  • Input Sky Target: Az = 180.0°, El = 89.0° (inside e -> 90° keyhole!)    │
│  • Avoidance Path: Kinematics::solveTarget() clamps El from 89.0° to       │
│    85.0° (90° - 5° ZENITH_KEYHOLE_DEG) and DLS damps J^T(J*J^T + λ²I)^-1   │
│    with λ = 0.15 -> 0.50 so cos(e) never approaches 0 (cos 5° = 99.6% P).  │
│  • Move 1: Servo 1 (Yaw D9) -> 90.0° (Panel Yaw = 180.0°)                  │
│  • Move 2: Servo 2 (Tilt D10) -> 85.0° (Clamped outside keyhole)           │
│  • Detach both servos -> Sleep / Hold 15 s                                 │
└────────────────────────────────────┬───────────────────────────────────────┘
                                     ▼
┌────────────────────────────────────────────────────────────────────────────┐
│ WP3: Singularity #1 Avoidance — Dual-Branch Flip (yaw+180°, 180°-e)        │
│  • Input Sky Target: Az = 10.0° (NNE, near the 0°/360° hard stop), El=65°  │
│  • Avoidance Path: Direct Branch 0 (Yaw=10°, Tilt=65°) would force a       │
│    170° yaw sweep near the 0° mechanical stop. Kinematics evaluates        │
│    Branch 1 (Flipped): Panel Yaw = 10°+180° = 190.0° (S1=95°),             │
│    Panel Tilt = 180°-65° = 115.0° (S2=115°, past vertical).                │
│    Yields identical sky normal n(10°,65°) with only 10° panel yaw delta!   │
│  • Move 1: Servo 1 (Yaw D9) -> 95.0° (Panel Yaw = 190.0°, 10° move!)       │
│  • Move 2: Servo 2 (Tilt D10) -> 115.0° (Flipped branch over the top)      │
│  • Detach both servos -> Sleep / Hold 15 s                                 │
└────────────────────────────────────┬───────────────────────────────────────┘
                                     ▼
┌────────────────────────────────────────────────────────────────────────────┐
│ WP4: Afternoon West Tracking (Return to Normal Branch 0)                   │
│  • Input Sky Target: Az = 260.0° (West), El = 25.0°                        │
│  • Kinematics Solution: Branch 0 (Normal) -> Panel Yaw=260° (S1=130°),     │
│                         Panel Tilt=25° (S2=25°)                            │
│  • Move 1: Servo 1 (Yaw D9) -> 130.0° (Panel Yaw = 260.0°)                 │
│  • Move 2: Servo 2 (Tilt D10) -> 25.0°                                     │
│  • Detach both servos -> Sleep / Hold 15 s                                 │
└────────────────────────────────────┬───────────────────────────────────────┘
                                     ▼
┌────────────────────────────────────────────────────────────────────────────┐
│ WP5: Singularity #2 Avoidance — Night Homing via Long-Way Unwrapped Yaw    │
│  • Input Sky Target: Night Home East/Vertical (Az = 90.0°, El = 0.0°)      │
│  • Avoidance Path: Naive shortest-angle mod-360° math from 260° to 90°     │
│    would try +190° across the 360°/0° mechanical hard stop (impossible on  │
│    a 0..180° servo with 1:2 gear). Kinematics::planYawUnwrapped() forces   │
│    the safe long-way unwind through South: 260° -> 180° -> 90° (-170°      │
│    panel yaw = S1 130° -> 45°), followed by Tilt -> 0° (panel vertical).   │
│  • Move 1: Servo 1 (Yaw D9) unwinds 130.0° -> 45.0° (Panel 260° -> 90°)    │
│  • Move 2: Servo 2 (Tilt D10) -> 0.0° (Vertical East sunrise home)         │
│  • Detach both servos -> Night Homing Sleep 60 s -> Loop back to WP1       │
└────────────────────────────────────────────────────────────────────────────┘
```

