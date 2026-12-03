/**
 * @file SolarTracker.ino
 * @brief Master Orchestrator for Dual-Axis Autonomous Solar Tracking System
 * 
 * Hardware Target:
 * - MCU: Arduino Nano 33 BLE Sense (Nordic nRF52840, 3.3V Logic)
 * - Actuators: 2x MG90S Micro Servos (Tilt 1:1 gearbox, Yaw 1:2 gearbox; each 0-180 deg)
 * - Power: 18650 Li-Ion (3.7V) -> Adafruit BQ25185 charger with 5V Boost (servo rail)
 *          Buffer: 470uF - 1000uF Electrolytic Capacitor across the 5V rail
 * - Sensors:
 *   * DS3231 (I2C) or DS1302 (3-wire) Real-Time Clock, auto-detected at boot
 *   * INA260 solar panel voltage / current / power monitor
 *   * LSM9DS1 9-DoF IMU (Onboard Nano 33 BLE Sense - mounted to solar panel)
 *   * AS7343 14-channel spectral sensor + APDS9960 Ambient Light (Onboard)
 *   * HTS221 / HS3003 Temperature & Humidity Sensor (Onboard)
 * - Host Interface:
 *   * Raspberry Pi 4 (BLE GATT Client) <---> Nano 33 BLE Sense (BLE GATT Server)
 * 
 * Architecture Principle:
 * - Strictly non-blocking execution using millis() timing (NO delay() in loop).
 * - Fully modular design (.h/.cpp pairs for all drivers and algorithms).
 * - Hardware Watchdog protection (nRF52840 WDT) against system freezes.
 * - Automatic I2C bus recovery if slave devices lock up the SDA line.
 */

#include <Arduino.h>
#include <Wire.h>

// Core system definitions and configuration
#include "Config.h"
#include "Types.h"
#include "TaskScheduler.h"

// Hardware driver and algorithmic modules
#include "RTCModule.h"          // DS3231 / DS1302 Real-Time Clock driver (auto-detected)
#include "PowerModule.h"        // INA260 solar panel voltage / current / power monitor
#include "BatteryMonitor.h"     // 18650 battery voltage (BQ25185 BAT pin via divider)
#include "SpectralModule.h"     // AS7343 14-channel raw spectral sensor
#include "SunTracker.h"         // NOAA / PSA Astronomical Sun Ephemeris Engine
#include "IMUModule.h"          // LSM9DS1 Panel attitude / pitch-roll estimation
#include "LightModule.h"        // APDS9960 Ambient Light & Photodiode array
#include "TempModule.h"         // HTS221/HS3003 Thermal monitor with 25°C derating
#include "ServoController.h"    // Slew-rate limited MG90S dual-axis servo driver
#include "TrackingController.h" // Hybrid control engine (Sun + Optics + Temp + IMU)
#include "I2CManager.h"         // I2C bus health monitor & clock-toggling recovery
#include "Watchdog.h"           // nRF52840 Hardware Watchdog Timer
#include "BLEComm.h"            // BLE GATT Server for Raspberry Pi 4 communication
#include "StepHold.h"           // Phase 9 step-and-hold low-power scheduler
#include "Filters.h"            // EMA + 5-tap FIR LayeredComplementaryFilter for Pi telemetry
#include "MLModule.h"           // Edge Impulse v1.0.2 5-class weather/light classifier (p769)
#include "FlashStore.h"         // Phase 9b Step 4: Rotating flash persistence for servo pose & calibration
#include "Kinematics.h"         // Phase 8 kinematics (runtime calibrated yaw zero)
#include "PositionGuard.h"      // Phase 9b Step 3 & Step 5: 15-min check & safe startup homing
#include "DemoRunner.h"         // Phase 11: Fixed-path demonstration & 3-singularity test loop

// =============================================================================
// GLOBAL TELEMETRY CONTAINER
// =============================================================================
// Central data structure holding current system state, sensor readings,
// commanded servo angles, and error flags. Accessible across modules.
SystemTelemetry g_telemetry = {
    .timestampMs    = 0,
    .mode           = TRACKING_MODE_INIT,
    .dateTime       = {0, 0, 0, 0, 0, 0, false},
    .sun            = {0.0f, 0.0f, 90.0f, false, false},
    .imu            = {0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, false},
    .optics         = {0.0f, 0, 0, 0, 0, 0.0f, 0.0f, 0.0f, false, false},
    .thermal        = {20.0f, 20.0f, 50.0f, false, false},
    .servo          = {Config::Servos::PARK_PAN_DEG, Config::Servos::PARK_TILT_DEG,
                       Config::Servos::PARK_PAN_DEG, Config::Servos::PARK_TILT_DEG, false, false},
    .batteryVoltage = 3.7f,
    .errorFlags     = ErrorFlags::ERR_NONE,
    .power          = {0.0f, 0.0f, 0.0f, false},
    .battery        = {3.7f, false, false, false, false},
    .spectral       = {{0}, 0, 0, 0, false, false},
    .filtered       = {20.0f, 50.0f, 0.0f, 0, 0, 0, 0, 0.0f, 0.0f, 0.0f, 3.7f, {0}, false},
    .ml             = {{0.0f, 0.0f, 0.0f, 0.0f, 0.0f}, ML_CLASS_UNKNOWN, 0.0f, false, false, false}
};

// =============================================================================
// SENSOR FILTER BANK (Raw stays in g_telemetry for ML; Filtered goes to Pi)
// =============================================================================
// Tuned for WAKE_SETTLE_MS = 10000 ms (10 s) and FIR_SIZE = 5:
//   - Light (5 Hz -> 50 reads in 10s)     : alpha = 0.15
//   - Power / Batt (1 Hz -> 10 reads in 10s): alpha = 0.25 (N = 7)
//   - Temp / Spec (0.5 Hz -> 5 reads in 10s): alpha = 0.33 (N = 5)
static LayeredComplementaryFilter g_filtTemp(0.33f);
static LayeredComplementaryFilter g_filtHum(0.33f);
static LayeredComplementaryFilter g_filtLux(0.15f);
static LayeredComplementaryFilter g_filtApdsR(0.15f);
static LayeredComplementaryFilter g_filtApdsG(0.15f);
static LayeredComplementaryFilter g_filtApdsB(0.15f);
static LayeredComplementaryFilter g_filtApdsC(0.15f);
static LayeredComplementaryFilter g_filtPanelV(0.25f);
static LayeredComplementaryFilter g_filtPanelI(0.25f);
static LayeredComplementaryFilter g_filtPanelP(0.25f);
static LayeredComplementaryFilter g_filtBattV(0.25f);
static LayeredComplementaryFilter g_filtSpec[SPEC_CHANNEL_COUNT] = {
    LayeredComplementaryFilter(0.33f), LayeredComplementaryFilter(0.33f),
    LayeredComplementaryFilter(0.33f), LayeredComplementaryFilter(0.33f),
    LayeredComplementaryFilter(0.33f), LayeredComplementaryFilter(0.33f),
    LayeredComplementaryFilter(0.33f), LayeredComplementaryFilter(0.33f),
    LayeredComplementaryFilter(0.33f), LayeredComplementaryFilter(0.33f),
    LayeredComplementaryFilter(0.33f), LayeredComplementaryFilter(0.33f),
    LayeredComplementaryFilter(0.33f), LayeredComplementaryFilter(0.33f)
};
static uint8_t g_filtSpecLastGain = 255;

// Central non-blocking task scheduler instance
TaskScheduler g_scheduler;

// =============================================================================
// FORWARD DECLARATIONS FOR PERIODIC SCHEDULED TASKS
// =============================================================================
void taskUpdateRTC();           // 1 Hz:   Read DS3231 timestamp
void taskCalculateSunPosition();// 0.2 Hz: Compute solar azimuth & elevation
void taskReadSensors();         // 20 Hz:  Sample IMU (20Hz), Light (5Hz), Temp (0.5Hz)
void taskReadPower();           // 1 Hz:   INA260 panel power + battery voltage
void taskReadSpectral();        // 0.5 Hz: AS7343 14-channel frame (skipped while servos move)
void taskUpdateControlLoop();   // 5 Hz:   Evaluate hybrid tracking & thermal derate
void taskStepServos();          // 50 Hz:  Interpolate rate-limited servo steps
void taskPollBLE();             // 10 Hz:  Handle BLE events & notify Pi 4
void taskLogTelemetry();        // 1 Hz:   Output diagnostic status to USB Serial

// =============================================================================
// SETUP ROUTINE (RUNS ONCE AT POWER-UP)
// =============================================================================
void setup() {
    // -------------------------------------------------------------------------
    // Step 1: Initialize Serial Communications
    // -------------------------------------------------------------------------
    Serial.begin(115200);

    // Non-blocking wait for USB Serial terminal (up to 2.5s).
    // If USB is not connected (e.g. running on 18650 battery outdoors), the MCU
    // automatically times out and continues standalone operation.
    uint32_t startWait = millis();
    while (!Serial && (millis() - startWait < 2500)) {
        // Wait or timeout
    }

    Serial.println(F("\n=============================================="));
    Serial.println(F("     Dual-Axis Solar Tracker Initialization    "));
    Serial.println(F("     Target: Arduino Nano 33 BLE Sense         "));
    Serial.println(F("=============================================="));

    // -------------------------------------------------------------------------
    // Step 2: Initialize Hardware Watchdog Timer
    // -------------------------------------------------------------------------
    // Configures the Nordic nRF52840 internal 32.768 kHz hardware watchdog with a
    // 5-second timeout. If the MCU deadlocks or locks on I2C, it auto-reboots.
    g_watchdog.begin(5000);
    if (g_watchdog.wasResetByWatchdog()) {
        g_telemetry.errorFlags |= ErrorFlags::ERR_WATCHDOG_RESET;
        Serial.println(F("[WDT] WARNING: System recovered from prior Watchdog Reset!"));
    } else {
        Serial.println(F("[WDT] Hardware Watchdog active (5000 ms timeout)."));
    }

    // -------------------------------------------------------------------------
    // Step 3: Initialize I2C Bus with Error Recovery Support
    // -------------------------------------------------------------------------
    // Configures TwoWire at 400kHz fast mode and performs an initial device scan.
    g_i2cManager.begin(Wire, 400000);
    g_i2cManager.scanBus(&Serial);

    // -------------------------------------------------------------------------
    // Step 4: Initialize Real-Time Clock (DS3231 on I2C, or DS1302 on 3-wire GPIO)
    // -------------------------------------------------------------------------
    // The RTC driver auto-detects the chip: DS3231 is probed on I2C 0x68 first, then the
    // DS1302 is tried on its GPIO pins. The rest of the firmware does not care which one.
    if (g_rtcModule.begin(Wire)) {
        Serial.print(F("[RTC] "));
        Serial.print(g_rtcModule.getTypeName());
        Serial.println(F(" detected and initialized."));
        if (!g_rtcModule.hasAlarm()) {
            Serial.println(F("[RTC] NOTE: No hardware alarm on this RTC; low-power wake will use the MCU timer."));
        }
        if (g_rtcModule.hasLostPower()) {
            g_telemetry.errorFlags |= ErrorFlags::ERR_RTC_LOST_POWER;
            Serial.println(F("[RTC] WARNING: Oscillator stopped or lost power! Time uncalibrated (sync via BLE)."));
        } else {
            SystemDateTime testTime;
            if (g_rtcModule.readDateTime(testTime)) {
                Serial.print(F("[RTC] Current Time: "));
                Serial.print(testTime.year); Serial.print('-');
                Serial.print(testTime.month); Serial.print('-');
                Serial.print(testTime.day); Serial.print(' ');
                Serial.print(testTime.hour); Serial.print(':');
                Serial.print(testTime.minute); Serial.print(':');
                Serial.println(testTime.second);
            }
        }
    } else {
        g_telemetry.errorFlags |= ErrorFlags::ERR_SENSOR_OFFLINE;
        Serial.println(F("[RTC] ERROR: No RTC found (DS3231 at 0x68 or DS1302 on its GPIO pins)!"));
    }

    // -------------------------------------------------------------------------
    // Step 5: Configure Geographic Coordinates for Solar Ephemeris
    // -------------------------------------------------------------------------
    g_sunTracker.setLocation(Config::Location::DEFAULT_LATITUDE_DEG,
                             Config::Location::DEFAULT_LONGITUDE_DEG,
                             Config::Location::DEFAULT_TIMEZONE_UTC);
    Serial.println(F("[SUN] Ephemeris engine initialized with local coordinates."));

    // -------------------------------------------------------------------------
    // Step 6: Initialize LSM9DS1 IMU (Mounted on Solar Panel)
    // -------------------------------------------------------------------------
    if (g_imuModule.begin()) {
        Serial.print(F("[IMU] initialized successfully: "));
        Serial.println(IMUModule::chipName());
    } else {
        g_telemetry.errorFlags |= ErrorFlags::ERR_SENSOR_OFFLINE;
        Serial.print(F("[IMU] WARNING: IMU not detected! Driver: "));
        Serial.println(IMUModule::chipName());
    }

    // -------------------------------------------------------------------------
    // Step 7: Initialize Light Sensors (APDS9960) and Rev 2 Power / Spectral Sensors
    // -------------------------------------------------------------------------
    if (g_lightModule.begin(LightModule::OPTICAL_SOURCE_APDS9960_ONLY)) {
        Serial.println(F("[LIGHT] APDS9960 optical sensor initialized."));
    } else {
        Serial.println(F("[LIGHT] WARNING: APDS9960 not detected!"));
    }

    // INA260: solar panel voltage / current / power (between panel and BQ25185 input)
    if (g_powerModule.begin(Wire)) {
        Serial.println(F("[POWER] INA260 panel power monitor initialized."));
    } else {
        g_telemetry.errorFlags |= ErrorFlags::ERR_POWER_MON_OFFLINE;
        Serial.println(F("[POWER] WARNING: INA260 not detected at 0x40!"));
    }

    // Battery voltage from the BQ25185 board BAT pin (resistor divider into ADC)
    g_batteryMonitor.begin();
    Serial.println(F("[BATT] Battery voltage monitor ready (BAT pin via divider)."));

    // AS7343: all 14 spectral channels, raw counts only
    if (g_spectralModule.begin(Wire)) {
        Serial.println(F("[SPECTRAL] AS7343 14-channel sensor initialized."));
    } else {
        g_telemetry.errorFlags |= ErrorFlags::ERR_SPECTRAL_OFFLINE;
        Serial.println(F("[SPECTRAL] WARNING: AS7343 not detected (or Adafruit_AS7343 library missing)!"));
    }

    // -------------------------------------------------------------------------
    // Step 8: Initialize Temperature & Humidity Monitor (HTS221 / HS3003)
    // -------------------------------------------------------------------------
    if (g_tempModule.begin()) {
        Serial.print(F("[TEMP] Temperature sensor initialized. Source: "));
        Serial.println(g_tempModule.getActiveSensor());
    } else {
        Serial.println(F("[TEMP] WARNING: No temperature sensor responding!"));
    }

    // -------------------------------------------------------------------------
    // Step 9: Restore Persisted Pose & Calibration from Flash (Phase 9b Step 4)
    //         and Initialize MG90S Dual-Axis Servos (no jump on reboot!)
    // -------------------------------------------------------------------------
    float initPanDeg  = Config::Servos::PARK_PAN_DEG;
    float initTiltDeg = Config::Servos::PARK_TILT_DEG;
    if (g_flashStore.begin()) {
        const FlashRecord &rec = g_flashStore.record();
        initPanDeg  = rec.panServoDeg;
        initTiltDeg = rec.tiltServoDeg;
        const bool yaw180 = (rec.flags & FlashFlags::YAW_180_MODE) != 0;
        const bool panInv = (rec.flags & FlashFlags::PAN_INVERTED) != 0;
        Kinematics::setYaw180Mode(yaw180, false);
        Kinematics::setYawServo0PanelDeg(rec.yawServo0PanelDeg);
        g_servoController.setInverted(panInv, ((rec.flags & FlashFlags::TILT_INVERTED) != 0) || (rec.tiltDirSign < 0));
        g_imuModule.setPitchOffset(rec.tiltOffsetDeg);
        Serial.print(F("[FLASH] Restored pose (Pan="));
        Serial.print(initPanDeg, 1);
        Serial.print(F(" deg, Tilt="));
        Serial.print(initTiltDeg, 1);
        Serial.print(F(" deg, YawMode="));
        Serial.print(yaw180 ? F("180(1:1)") : F("360(1:2)"));
        Serial.print(F(", PanInv="));
        Serial.print(panInv ? 1 : 0);
        Serial.print(F(", YawZero="));
        Serial.print(rec.yawServo0PanelDeg, 1);
        Serial.print(F(" deg, seq="));
        Serial.print(rec.seq);
        Serial.println(F(")."));
    } else {
        Serial.println(F("[FLASH] No valid saved pose in flash (first boot). Type 'home' in Serial or send BLE 0x08 for safe homing."));
    }

    // Leave servos detached on boot (attachOnBoot = false) so gears never jump unexpectedly on power-up
    if (g_servoController.begin(Config::Pins::SERVO_PAN_PIN, Config::Pins::SERVO_TILT_PIN,
                                initPanDeg, initTiltDeg, false)) {
        g_telemetry.servo.panCurrentDeg  = initPanDeg;
        g_telemetry.servo.tiltCurrentDeg = initTiltDeg;
        g_telemetry.servo.panTargetDeg   = initPanDeg;
        g_telemetry.servo.tiltTargetDeg  = initTiltDeg;
        Serial.println(F("[SERVO] MG90S Servo controller initialized (restored pose, detached until commanded)."));
    }

    // Optional automatic first-boot commissioning (safe 2.5 deg tilt probe -> vertical -> compass sweep)
    if (Config::Homing::AUTO_COMMISSION_ON_FIRST_BOOT && !g_flashStore.hasValidRecord()) {
        g_positionGuard.runCommissioning(g_telemetry);
    }

    // -------------------------------------------------------------------------
    // Step 10: Initialize Hybrid Tracking Control Engine
    // -------------------------------------------------------------------------
    g_trackingController.begin();
    Serial.println(F("[CONTROL] Hybrid tracking engine initialized."));

    // Step-and-hold low-power scheduler (Phase 9). Default OFF (Config::Features::ENABLE_STEP_HOLD);
    // can be switched on at runtime with BLE command 0x07.
    g_stepHold.begin();
    Serial.println(g_stepHold.isEnabled() ? F("[STEPHOLD] Enabled: wake / plan / move / sleep cycle.")
                                          : F("[STEPHOLD] Disabled: continuous tracking (BLE cmd 0x07 enables)."));

    // Phase 11 Demonstration Runner (Fixed path + 3-singularity avoidance; toggle via BLE cmd 0x09 or Serial 'demo on'/'demo off')
    g_demoRunner.begin();
    Serial.println(g_demoRunner.isActive() ? F("[DEMO] Phase 11 Demo Mode ACTIVE.")
                                           : F("[DEMO] Standby (send BLE cmd 0x09 or Serial 'demo on' to start)."));

    // Edge Impulse ML weather/light classifier (p769 v1.0.2: Artificial light, Indoor, No light, Overcast, Sun)
    if (g_mlModule.begin()) {
        Serial.println(F("[ML] Edge Impulse p769 v1.0.2 (28-input -> 5-class) initialized."));
    } else {
        Serial.println(F("[ML] WARNING: Edge Impulse p769_inferencing library not active!"));
    }

    // -------------------------------------------------------------------------
    // Step 11: Initialize BLE GATT Server (Raspberry Pi 4 Interface)
    // -------------------------------------------------------------------------
    if (g_bleComm.begin("SolarTracker-MCU")) {
        Serial.println(F("[BLE] GATT Server active and advertising."));
    } else {
        Serial.println(F("[BLE] WARNING: BLE failed to initialize!"));
    }

    // -------------------------------------------------------------------------
    // Step 12: Register Scheduled Tasks in Non-Blocking Dispatcher
    // -------------------------------------------------------------------------
    g_scheduler.addTask("Servos",   Config::Intervals::SERVO_UPDATE_MS,    taskStepServos);
    g_scheduler.addTask("Sensors",  Config::Intervals::IMU_UPDATE_MS,      taskReadSensors);
    g_scheduler.addTask("Power",    Config::Intervals::POWER_UPDATE_MS,    taskReadPower);
    g_scheduler.addTask("Spectral", Config::Intervals::SPECTRAL_UPDATE_MS, taskReadSpectral);
    g_scheduler.addTask("RTC",      Config::Intervals::RTC_UPDATE_MS,      taskUpdateRTC);
    g_scheduler.addTask("SunCalc",  Config::Intervals::SUN_CALC_MS,        taskCalculateSunPosition);
    g_scheduler.addTask("Control",  Config::Intervals::LIGHT_UPDATE_MS,    taskUpdateControlLoop);
    g_scheduler.addTask("BLE",      Config::Intervals::BLE_UPDATE_MS,      taskPollBLE);
    g_scheduler.addTask("Logging",  Config::Intervals::TELEMETRY_PRINT_MS, taskLogTelemetry);

    g_telemetry.mode = TRACKING_MODE_STANDBY;
    Serial.println(F("[INIT] Scheduler ready. Entering main non-blocking loop.\n"));
}

// =============================================================================
// MAIN SUPER-LOOP (CONTINUOUS NON-BLOCKING EXECUTION)
// =============================================================================
void loop() {
    // 1. Refresh hardware watchdog timer (must be called continuously to prevent MCU reset)
    g_watchdog.kick();

    // 2. Step-and-hold sleep (Phase 9): while sleeping only short sleep slices run. Each slice
    //    kicks the watchdog (the nRF52 WDT cannot be stopped) and checks the wake conditions.
    if (g_stepHold.isSleeping()) {
        g_stepHold.sleepSlice();
        return;
    }

    // 3. Dispatch all scheduled tasks based on millis() intervals (zero delay)
    g_scheduler.run();

    // 4. Phase 11 Demo Mode OR Phase 9 Step-and-hold state machine
    //    When Demo Mode is active, normal astronomical tracking and StepHold are paused.
    if (g_demoRunner.isActive()) {
        g_demoRunner.update(g_telemetry);
    } else {
        g_stepHold.update(g_telemetry);
    }

    // 5. Handle Phase 9b Step 5 homing & Phase 11 demo triggers (via BLE or USB Serial)
    if (g_bleComm.consumeHomingRequest()) {
        if (g_demoRunner.isActive()) g_demoRunner.setActive(false);
        g_positionGuard.runCommissioning(g_telemetry);
    }
    static char serialBuf[32];
    static uint8_t serialLen = 0;
    while (Serial.available()) {
        char c = (char)Serial.read();
        if (c == '\r' || c == '\n') {
            if (serialLen > 0) {
                serialBuf[serialLen] = '\0';
                String cmd(serialBuf);
                serialLen = 0;
                cmd.trim();
                cmd.toLowerCase();
                if (cmd == "home") {
                    if (g_demoRunner.isActive()) g_demoRunner.setActive(false);
                    g_positionGuard.runCommissioning(g_telemetry);
                } else if (cmd == "flash_reset") {
                    g_flashStore.eraseAll();
                    Serial.println(F("[FLASH] Erased all rotating flash slots."));
                } else if (cmd == "demo" || cmd == "demo on" || cmd == "demo start") {
                    g_demoRunner.setActive(true);
                } else if (cmd == "demo off" || cmd == "demo stop" || cmd == "normal") {
                    g_demoRunner.setActive(false);
                } else if (cmd == "yaw 180" || cmd == "yaw180") {
                    const bool wasDemo = g_demoRunner.isActive();
                    if (wasDemo) g_demoRunner.setActive(false);
                    Kinematics::setYaw180Mode(true, true);
                    g_flashStore.saveYawMode(true, Kinematics::getYawServo0PanelDeg(), Kinematics::activeYawGearRatio());
                    if (wasDemo) g_demoRunner.setActive(true);
                    Serial.println(F("[KIN] Switched to 180-deg Yaw Mode (1:1 direct: 0=East, 90=South, 180=West + flip)."));
                } else if (cmd == "yaw 360" || cmd == "yaw360") {
                    const bool wasDemo = g_demoRunner.isActive();
                    if (wasDemo) g_demoRunner.setActive(false);
                    Kinematics::setYaw180Mode(false, true);
                    g_flashStore.saveYawMode(false, Kinematics::getYawServo0PanelDeg(), Kinematics::activeYawGearRatio());
                    if (wasDemo) g_demoRunner.setActive(true);
                    Serial.println(F("[KIN] Switched to 360-deg Yaw Mode (1:2 gear: 0=North, 90=South, 180=North)."));
                } else if (cmd == "pan inv" || cmd == "pan rev" || cmd == "pan invert") {
                    const bool nextInv = !g_servoController.isPanInverted();
                    const bool wasDemo = g_demoRunner.isActive();
                    if (wasDemo) g_demoRunner.setActive(false);
                    g_servoController.setPanInvertedSmooth(nextInv);
                    g_flashStore.savePanInverted(nextInv, g_servoController.getCurrentPan());
                    if (wasDemo) g_demoRunner.setActive(true);
                    Serial.print(F("[SERVO] Pan direction inversion -> "));
                    Serial.println(nextInv ? F("INVERTED (1)") : F("NORMAL (0)"));
                }
            }
        } else if (serialLen < sizeof(serialBuf) - 1) {
            serialBuf[serialLen++] = c;
        }
    }
}

// =============================================================================
// PERIODIC MODULE TASK IMPLEMENTATIONS
// =============================================================================

/**
 * @brief Reads real-time timestamp from DS3231 RTC (Runs at 1 Hz)
 */
void taskUpdateRTC() {
    g_telemetry.timestampMs = millis();
    g_rtcModule.readDateTime(g_telemetry.dateTime);
}

/**
 * @brief Computes astronomical sun position from RTC date/time (Runs at 0.2 Hz)
 * Automatically transitions to night stow parking mode when the sun sets below the horizon.
 */
void taskCalculateSunPosition() {
    // Pause normal sun ephemeris updates while Phase 11 Fixed-Path Demo Mode is running
    if (g_demoRunner.isActive()) {
        return;
    }
    if (!g_telemetry.dateTime.isValid) {
        return;
    }

    // Calculate topocentric solar azimuth and elevation
    g_telemetry.sun = g_sunTracker.calculate(g_telemetry.dateTime);

    // Automatic day/night state transition (do not override user Maintenance Park)
    if (g_trackingController.isParkOverride()) {
        g_telemetry.mode = TRACKING_MODE_PARKED_NIGHT;
    } else if (!g_telemetry.sun.isSunAboveHorizon) {
        if (g_telemetry.mode != TRACKING_MODE_MANUAL) {
            g_telemetry.mode = TRACKING_MODE_PARKED_NIGHT;
        }
    } else if (g_telemetry.mode == TRACKING_MODE_PARKED_NIGHT || g_telemetry.mode == TRACKING_MODE_STANDBY) {
        g_telemetry.mode = TRACKING_MODE_ASTRONOMICAL;
    }
}

/**
 * @brief Periodic sensor sampling pipeline with staggered sampling rates
 * - IMU (LSM9DS1): 20 Hz (smooth panel attitude feedback)
 * - Light (APDS9960): 5 Hz (ambient lux & differential gradients)
 * - Thermal (HTS221/HS3003): 0.5 Hz (panel temperature & >=25°C derate check)
 */
void taskReadSensors() {
    // 1. Read IMU orientation of solar panel (20 Hz)
    g_imuModule.update(g_telemetry.imu);

    // 2. Read Light / Optical sensors (5 Hz) — Raw kept in g_telemetry.optics for ML
    static uint32_t lastLightPoll = 0;
    if (millis() - lastLightPoll >= Config::Intervals::LIGHT_UPDATE_MS) {
        lastLightPoll = millis();
        if (g_lightModule.update(g_telemetry.optics) && g_telemetry.optics.isValid) {
            g_telemetry.filtered.ambientLux = g_filtLux.process(g_telemetry.optics.ambientLux);
            g_telemetry.filtered.apdsRed    = (uint16_t)roundf(g_filtApdsR.process((float)g_telemetry.optics.rawRed));
            g_telemetry.filtered.apdsGreen  = (uint16_t)roundf(g_filtApdsG.process((float)g_telemetry.optics.rawGreen));
            g_telemetry.filtered.apdsBlue   = (uint16_t)roundf(g_filtApdsB.process((float)g_telemetry.optics.rawBlue));
            g_telemetry.filtered.apdsClear  = (uint16_t)roundf(g_filtApdsC.process((float)g_telemetry.optics.rawClear));
            g_telemetry.filtered.isValid    = true;
        }
    }

    // 3. Read Thermal status & check >= 25°C threshold (0.5 Hz) — Raw kept in g_telemetry.thermal
    static uint32_t lastTempPoll = 0;
    if (millis() - lastTempPoll >= Config::Intervals::TEMP_UPDATE_MS) {
        lastTempPoll = millis();
        if (g_tempModule.update(g_telemetry.thermal) && g_telemetry.thermal.isValid) {
            g_telemetry.filtered.panelTempC       = g_filtTemp.process(g_telemetry.thermal.panelTempC);
            g_telemetry.filtered.relativeHumidity = g_filtHum.process(g_telemetry.thermal.relativeHumidity);
            g_telemetry.filtered.isValid          = true;
        }
    }

    // 4. Monitor I2C bus health and set telemetry alert flag if bus errors occur
    if (!g_i2cManager.isHealthy()) {
        g_telemetry.errorFlags |= ErrorFlags::ERR_I2C_BUS_FAULT;
    } else {
        g_telemetry.errorFlags &= ~ErrorFlags::ERR_I2C_BUS_FAULT;
    }
}

/**
 * @brief Reads INA260 panel V/I/P and battery voltage (Runs at 1 Hz)
 * Also derives low / critical battery alerts and infers charging from panel power.
 */
void taskReadPower() {
    // Panel side (INA260) — Raw kept in g_telemetry.power for ML
    if (g_powerModule.update(g_telemetry.power)) {
        g_telemetry.errorFlags &= ~ErrorFlags::ERR_POWER_MON_OFFLINE;
        g_telemetry.filtered.busVoltageV = g_filtPanelV.process(g_telemetry.power.busVoltageV);
        g_telemetry.filtered.currentMA   = g_filtPanelI.process(g_telemetry.power.currentMA);
        g_telemetry.filtered.powerMW     = g_filtPanelP.process(g_telemetry.power.powerMW);
        g_telemetry.filtered.isValid     = true;
    } else if (g_powerModule.isOnline()) {
        // Chip was found at boot but this read failed: flag it
        g_telemetry.errorFlags |= ErrorFlags::ERR_POWER_MON_OFFLINE;
    }

    // Battery side (ADC on BAT pin); panel power is used to infer charging
    float panelMW = g_telemetry.power.isValid ? g_telemetry.power.powerMW : 0.0f;
    if (g_batteryMonitor.update(g_telemetry.battery, panelMW)) {
        g_telemetry.batteryVoltage            = g_telemetry.battery.voltageV; // Keep legacy field in sync
        g_telemetry.filtered.batteryVoltageV  = g_filtBattV.process(g_telemetry.battery.voltageV);
        g_telemetry.filtered.isValid          = true;
    }

    if (g_telemetry.battery.isLow) g_telemetry.errorFlags |= ErrorFlags::ERR_BATTERY_LOW;
    else                           g_telemetry.errorFlags &= ~ErrorFlags::ERR_BATTERY_LOW;

    if (g_telemetry.battery.isCritical) g_telemetry.errorFlags |= ErrorFlags::ERR_BATTERY_CRITICAL;
    else                                g_telemetry.errorFlags &= ~ErrorFlags::ERR_BATTERY_CRITICAL;
}

/**
 * @brief Reads one 14-channel AS7343 spectrum frame (Runs at 0.5 Hz)
 * The Adafruit library read is BLOCKING (~150 ms), so it is skipped while the servos are
 * moving (to keep motion smooth) and when the battery is critical (to save power).
 * Raw counts stay in g_telemetry.spectral for ML; filtered channels go to g_telemetry.filtered for Pi.
 * (Flicker Hz is NOT filtered.)
 */
void taskReadSpectral() {
    if (!g_spectralModule.isOnline()) return;
    if (g_telemetry.servo.isMoving) return;
    if (g_telemetry.battery.isCritical) return;

    if (g_spectralModule.update(g_telemetry.spectral)) {
        g_i2cManager.logTransaction(Config::I2C::AS7343_ADDR, 0);
        g_telemetry.errorFlags &= ~ErrorFlags::ERR_SPECTRAL_OFFLINE;

        // If auto-gain stepped to a new multiplier, re-seed spectral filters to the new scale
        const bool gainChanged = (g_filtSpecLastGain != g_telemetry.spectral.gainIndex);
        g_filtSpecLastGain = g_telemetry.spectral.gainIndex;

        for (uint8_t i = 0; i < SPEC_CHANNEL_COUNT; i++) {
            float rawCh = (float)g_telemetry.spectral.channels[i];
            if (gainChanged) {
                g_filtSpec[i].seed(rawCh);
            }
            g_telemetry.filtered.spectralChannels[i] = (uint16_t)roundf(g_filtSpec[i].process(rawCh));
        }
        g_telemetry.filtered.isValid = true;

        // Run Edge Impulse 5-class inference on the fresh RAW sensor values (raw -> ML)
        g_mlModule.update(g_telemetry);
    } else {
        g_i2cManager.logTransaction(Config::I2C::AS7343_ADDR, 1);
        g_telemetry.errorFlags |= ErrorFlags::ERR_SPECTRAL_OFFLINE;
    }
}

/**
 * @brief Main Decision Engine: Fuses Sun-Path, Optical Trim, Thermal Derating, and IMU Feedback (5 Hz)
 */
void taskUpdateControlLoop() {
    // Pause normal TrackingController while Phase 11 Fixed-Path Demo Mode is running
    if (g_demoRunner.isActive()) {
        return;
    }
    g_trackingController.update(g_telemetry);
}

/**
 * @brief Interpolates smooth rate-limited servo steps (Runs at 50 Hz)
 * Eliminates sudden mechanical jerks and avoids peak stall currents on the 5V booster rail.
 */
void taskStepServos() {
    g_servoController.update(g_telemetry.servo);
}

/**
 * @brief Polls BLE GATT events, handles incoming commands, and notifies Pi 4 (Runs at 10 Hz)
 */
void taskPollBLE() {
    g_bleComm.update(g_telemetry);
}

/**
 * @brief Streams 1 Hz diagnostic telemetry over USB Serial monitor
 */
void taskLogTelemetry() {
    Serial.print(F("[SYS] Mode: "));
    Serial.print(g_telemetry.mode);
    if (g_demoRunner.isActive()) {
        Serial.print(F("(DEMO WP"));
        Serial.print(g_demoRunner.getCurrentWaypointIndex() + 1);
        if (g_demoRunner.getPhase() == DemoRunner::DEMO_HOLD_SLEEP) {
            Serial.print(F(" Sleep:"));
            Serial.print(g_demoRunner.getRemainingSleepSec());
            Serial.print(F("s"));
        }
        Serial.print(F(")"));
    }
    Serial.print(F(" | Time: "));
    Serial.print(g_telemetry.dateTime.hour);
    Serial.print(':');
    Serial.print(g_telemetry.dateTime.minute);
    Serial.print(':');
    Serial.print(g_telemetry.dateTime.second);
    Serial.print(F(" | Sun(Az/El): "));
    Serial.print(g_telemetry.sun.azimuthDeg, 1);
    Serial.print(F(" / "));
    Serial.print(g_telemetry.sun.elevationDeg, 1);
    Serial.print(F(" | Panel IMU(P/R): "));
    Serial.print(g_telemetry.imu.pitchDeg, 1);
    Serial.print(F(" / "));
    Serial.print(g_telemetry.imu.rollDeg, 1);
    Serial.print(F(" | Temp: "));
    Serial.print(g_telemetry.thermal.panelTempC, 1);
    Serial.print(F(" C | Lux: "));
    Serial.print(g_telemetry.optics.ambientLux, 0);
    Serial.print(F(" | Servo(Pan/Tilt): "));
    Serial.print(g_telemetry.servo.panCurrentDeg, 1);
    Serial.print(F(" / "));
    Serial.print(g_telemetry.servo.tiltCurrentDeg, 1);
    Serial.print(F(" | Solar: "));
    Serial.print(g_telemetry.power.busVoltageV, 2);
    Serial.print(F("V "));
    Serial.print(g_telemetry.power.currentMA, 0);
    Serial.print(F("mA "));
    Serial.print(g_telemetry.power.powerMW, 0);
    Serial.print(F("mW | Batt: "));
    Serial.print(g_telemetry.battery.voltageV, 2);
    Serial.print(g_telemetry.battery.isChargingInferred ? F("V CHG") : F("V"));
    Serial.print(F(" | Spec(clear): "));
    Serial.print(g_telemetry.spectral.channels[SPEC_CLEAR_A]);
    Serial.print(F(" g"));
    Serial.print(g_telemetry.spectral.gainIndex);
    Serial.print(F(" flk:"));
    Serial.print(g_telemetry.spectral.flickerHz);
    Serial.print(F("Hz"));

    if (g_telemetry.ml.isValid) {
        Serial.print(F(" | ML: "));
        Serial.print(MLModule::className(g_telemetry.ml.predictedClass));
        Serial.print(F("("));
        Serial.print(g_telemetry.ml.confidence * 100.0f, 0);
        Serial.print(F("%)[S:"));
        Serial.print(g_telemetry.ml.scores[ML_CLASS_SUN], 2);
        Serial.print(F(" O:"));
        Serial.print(g_telemetry.ml.scores[ML_CLASS_OVERCAST], 2);
        Serial.print(F("]"));
    }

    if (g_telemetry.errorFlags != 0) {
        Serial.print(F(" | ALERTS: 0x"));
        Serial.print(g_telemetry.errorFlags, HEX);
    }
    Serial.println();
}
