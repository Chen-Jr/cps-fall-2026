#pragma once

#include <Arduino.h>

// -----------------------------------------------------------------------------
// Board revision of the Arduino Nano 33 BLE Sense (selects the onboard IMU driver)
//   1 = Rev1 (ABX00031): LSM9DS1 IMU        -> library "Arduino_LSM9DS1"
//   2 = Rev2 (ABX00069): BMI270 + BMM150    -> library "Arduino_BMI270_BMM150"
// Both libraries define a global named `IMU`, so only ONE can be compiled in.
// Override with a build flag, e.g. --build-property "compiler.cpp.extra_flags=-DNANO33BLE_SENSE_REV=1"
// -----------------------------------------------------------------------------
#ifndef NANO33BLE_SENSE_REV
    #define NANO33BLE_SENSE_REV 2
#endif

/**
 * @file Config.h
 * @brief Master System Configuration, Pin Mappings, Thresholds & Timing Parameters
 * 
 * ELECTRICAL ARCHITECTURE & SAFETY NOTES:
 * 1. Logic Levels:
 *    - Arduino Nano 33 BLE Sense uses 3.3V logic on ALL GPIO pins.
 *    - NEVER apply 5V directly to any GPIO pin on this board.
 * 2. Actuator Power Rail:
 *    - The 2x MG90S Micro Servos require 4.8V - 6.0V to operate reliably.
 *    - Power is supplied from the 18650 Li-ion battery (3.7V nominal) stepped up to
 *      5.0V via a dedicated 5V Booster (paired with BQ24074 / BQ25185 charger).
 *    - BUFFER CAPACITOR (470 uF to 1000 uF):
 *      Connected directly across the 5V Booster output rail (VCC to GND).
 *      Purpose: MG90S servos can draw 500mA - 800mA stall/inrush current during
 *      acceleration. The capacitor acts as a local energy reservoir, absorbing voltage
 *      droops and preventing brownout resets of the Nano 33 BLE microcontroller.
 * 3. I2C Bus:
 *    - DS3231 RTC (if fitted), INA260, AS7343, APDS9960, LSM9DS1, HTS221/HS3003 all run
 *      at 3.3V on the I2C bus. (The onboard APDS9960 / LSM9DS1 are on the internal Wire1 bus
 *      on Nano 33 BLE Sense Rev 1, so the external AS7343 at 0x39 does not clash with APDS9960.)
 * 4. RTC (Rev 2): either DS3231 (I2C) or DS1302 (3-wire GPIO) is supported and auto-detected.
 * 5. Power (Rev 2): INA260 measures solar panel V/I/P; the Adafruit BQ25185 board provides
 *    charging and the 5V boost. Battery voltage is read from its BAT pin through a divider.
 */

namespace Config {

    // =========================================================================
    // 1. Hardware Pin Assignments
    // =========================================================================
    namespace Pins {
        // MG90S Servos: PWM control lines driven with 3.3V logic from Nano 33 BLE
        // Servo VCC connects to 5V Booster (+ 470-1000uF Cap); GND is common.
        constexpr uint8_t SERVO_PAN_PIN   = 9;   // Pan (Azimuth / Horizontal Axis)
        constexpr uint8_t SERVO_TILT_PIN  = 10;  // Tilt (Elevation / Vertical Axis)

        // Optional auxiliary analog photodiode inputs (if using external optical array)
        constexpr uint8_t PHOTODIODE_EAST_PIN  = A0; // East photodiode
        constexpr uint8_t PHOTODIODE_WEST_PIN  = A1; // West photodiode
        constexpr uint8_t PHOTODIODE_TOP_PIN   = A2; // Top/Elevation photodiode

        // Battery voltage monitor pin. Connect the BQ25185 board BAT pin through a
        // 100k/100k divider (ratio 2:1, max 2.1V at 4.2V) with a ~100nF capacitor from
        // the pin to GND. The low source impedance + cap keep the nRF52840 ADC accurate.
        constexpr uint8_t BATTERY_VOLT_PIN     = A3;

        // RTC alarm input (DS3231 INT/SQW, open-drain, needs pull-up; active LOW).
        // Used in Phase 9 to wake the MCU from low-power sleep.
        constexpr uint8_t RTC_ALARM_PIN        = 2;

        // DS1302 3-wire interface (only used if a DS1302 is fitted instead of a DS3231)
        constexpr uint8_t DS1302_CE_PIN        = 4;  // Chip enable (RST)
        constexpr uint8_t DS1302_IO_PIN        = 5;  // Bidirectional data
        constexpr uint8_t DS1302_SCLK_PIN      = 6;  // Serial clock

        // I2C Hardware Pins (Nano 33 BLE default: A4 = SDA, A5 = SCL)
        constexpr uint8_t I2C_SDA_PIN          = A4;
        constexpr uint8_t I2C_SCL_PIN          = A5;

        // Optional servo-rail power gate (load switch / logic-level MOSFET enable, active HIGH).
        // 255 = not fitted. When fitted the servo 5V rail is only powered while the panel moves,
        // because the BQ25185 boost itself cannot be switched off (Phase 9).
        constexpr uint8_t SERVO_POWER_EN_PIN   = 255;
    }

    // =========================================================================
    // 2. Geographic Location (Site Coordinates for Solar Ephemeris)
    // =========================================================================
    namespace Location {
        // Update these coordinates for your tracker's deployment site
        constexpr float DEFAULT_LATITUDE_DEG   = 43.6532f;   // Latitude (+ North, - South) e.g., Toronto: 43.65 N
        constexpr float DEFAULT_LONGITUDE_DEG  = -79.3832f;  // Longitude (+ East, - West) e.g., Toronto: -79.38 W
        constexpr float DEFAULT_TIMEZONE_UTC   = -5.0f;      // Standard-time UTC offset (EST: -5.0; auto-DST adds +1.0 for EDT: -4.0)
        constexpr bool  ENABLE_AUTO_DST        = true;       // Auto North America DST (2nd Sun Mar 02:00 -> 1st Sun Nov 02:00)
    }

    // =========================================================================
    // 3. Servo Motion Dynamics & Physical Constraints
    // =========================================================================
    namespace Servos {
        // Safe physical rotation boundaries (Degrees) to prevent mechanical binding
        constexpr float PAN_MIN_DEG       = 0.0f;    // Azimuth minimum travel
        constexpr float PAN_MAX_DEG       = 180.0f;  // Azimuth maximum travel
        constexpr float TILT_MIN_DEG      = 0.0f;    // 0 deg = Flat horizon (horizontal)
        constexpr float TILT_MAX_DEG      = 180.0f;  // Servo range 0-180 (Rev 2 kinematics: 90 = zenith, 180 = far-side horizon)

        // Safe Stow / Night Parking Position
        // Note on tilt geometry: 0 deg = panel vertical (normal at horizon), 90 deg = panel flat (normal at zenith)
        constexpr float PARK_PAN_DEG      = 90.0f;   // Pan neutral / facing South
        constexpr float PARK_TILT_DEG     = 0.0f;    // Default vertical stow (set to 90.0f for flat horizontal stow)

        // Legacy (pre-Rev 2) mapping, no longer used by TrackingController. Phase 8 maps the
        // panel yaw through Config::Kin (1:2 gearbox: 0-360 deg panel yaw = 0-180 deg servo).
        constexpr float PAN_AZIMUTH_ZERO_DEG      = 90.0f;

        // Motion Smoothing & Rate Limiter:
        // Restricting velocity eliminates sudden acceleration current spikes on the booster rail
        constexpr float MAX_SLEW_RATE_DEG_PER_SEC = 25.0f; // Maximum speed in degrees/second
        constexpr uint16_t PULSE_MIN_US           = 544;   // MG90S standard minimum pulse width
        constexpr uint16_t PULSE_MAX_US           = 2400;  // MG90S standard maximum pulse width

        // Phase 9b: Sequenced Servo Control
        // Servo 1 (Pan / Yaw) always initiates and completes its movement first.
        // Servo 2 (Tilt) only initiates movement after Servo 1 reaches its target (or safety timeout).
        // This guarantees both servos never draw simultaneous inrush current from the 5V booster rail.
        constexpr bool     SEQUENCED_MOVE_ENABLED = true;
        constexpr uint32_t YAW_PHASE_TIMEOUT_MS   = 10000; // Safety cap so continuous yaw changes cannot starve tilt

        // Active Holding Torque after Sequenced Move:
        // Moves still run strictly 1-by-1 (Servo 1 Yaw -> Servo 2 Tilt) to prevent simultaneous inrush droop.
        // Once stationary, HOLD_BOTH_AFTER_MOVE re-attaches both servos so active torque resists panel weight/wind.
        // AUTO_DETACH_ENABLED = false keeps holding torque on while awake (sleep still detaches & clamps LOW).
        constexpr bool     HOLD_BOTH_AFTER_MOVE   = true;
        constexpr bool     AUTO_DETACH_ENABLED    = false;
    }

    // =========================================================================
    // 3b. Kinematics & Singularity-Safe Tracking (Phase 8)
    // =========================================================================
    // Panel normal n(yaw, e) = [cos e sin yaw, cos e cos yaw, sin e]  (x = East, y = North, z = Up)
    //   yaw : panel yaw, clockwise from North (same convention as sun azimuth), range 360 deg
    //   e   : panel elevation, 0 = horizon, 90 = zenith, 180 = horizon on the far side
    // Yaw servo (base) drives yaw through a 1:2 gearbox  -> servo deg = (yaw - YAW_SERVO0_PANEL_DEG) / 2
    // Tilt servo drives e directly (1:1)                -> servo deg = e
    namespace Kin {
        constexpr float YAW_GEAR_RATIO          = 2.0f;   // Panel yaw degrees per yaw-servo degree
        constexpr float TILT_GEAR_RATIO         = 1.0f;   // Panel elevation degrees per tilt-servo degree

        // Panel yaw that corresponds to yaw servo 0 deg == the position of the hard-stop SEAM.
        // Mount the base so that servo 0 / 180 points where the sun never goes:
        //   0.0   -> seam at NORTH (northern hemisphere, default; panel yaw 180 = South = servo 90)
        //   180.0 -> seam at SOUTH (southern hemisphere)
        constexpr float YAW_SERVO0_PANEL_DEG    = 0.0f;

        // Optional 180-deg Direct Yaw Mode (1:1 gear, switchable live via Web UI / BLE 0x0A / Serial):
        //   Pan servo 0..180 deg directly sweeps Panel Yaw 90 (East) -> 180 (South) -> 270 (West).
        //   Northern sky targets (270..360 and 0..90) are still 100% covered via Branch B over-the-top flip!
        constexpr bool  DEFAULT_YAW_180_MODE      = false;
        constexpr float YAW_180_GEAR_RATIO        = 1.0f;
        constexpr float YAW_180_SERVO0_PANEL_DEG  = 90.0f; // 0 deg servo = East (90), 90 = South (180), 180 = West (270)

        // Path offset: panel elevation is never commanded above this, so yaw never has to spin
        // fast around the zenith (cos 5 deg = 0.996 -> < 0.5 % power loss).
        constexpr float KEYHOLE_MAX_ELEV_DEG    = 85.0f;

        // Branch (flip) selection: (yaw, e) == (yaw + 180, 180 - e). Costs are in servo degrees.
        constexpr float SEAM_MARGIN_DEG         = 10.0f;  // Panel deg near the yaw hard stops to avoid
        constexpr float ELEV_LIMIT_MARGIN_DEG   = 3.0f;   // Panel deg near e = 0 / 180 to avoid
        constexpr float BRANCH_SEAM_PENALTY     = 200.0f; // Cost added when a branch sits at the seam
        constexpr float BRANCH_LIMIT_PENALTY    = 20.0f;  // Cost added near elevation limits
        constexpr float BRANCH_HYSTERESIS       = 5.0f;   // Extra cost to leave the current branch

        // Damped least squares (DLS): sigma_min of the Jacobian is |cos e|.
        //   lambda^2 = 0                                   when sigma_min >= DLS_SIGMA_EPS
        //   lambda^2 = DLS_LAMBDA2_MAX (1 - (sigma/eps)^2) below it
        constexpr float DLS_SIGMA_EPS           = 0.17f;  // ~ cos(80 deg)
        constexpr float DLS_LAMBDA2_MAX         = 0.03f;

        // Dead zone (panel degrees): yaw >= gear resolution (1 servo deg = 2 panel deg)
        constexpr float DEADZONE_YAW_DEG        = 2.0f;
        constexpr float DEADZONE_ELEV_DEG       = 1.0f;
        constexpr float DEADZONE_SINGULAR_EXTRA = 4.0f;   // Added to yaw dead zone as sigma_min -> 0
        constexpr float DEADZONE_LOWBATT_SCALE  = 2.0f;   // Dead zone multiplier when battery is low
    }

    // =========================================================================
    // 4. Control Engine Thresholds & Thermal Protection
    // =========================================================================
    namespace Tracking {
        // Thermal Derating Strategy:
        // Solar cell efficiency drops by ~0.4% per degree C above 25°C.
        // When panel temperature reaches 35°C or higher, the tracker tilts the panel away
        // by TEMP_DERATE_TILT_OFFSET degrees. This reduces direct normal irradiance:
        // G = G0 * cos(delta_theta), allowing the panel to shed heat and maintain optimal performance.
        constexpr float TEMP_DERATE_THRESHOLD_C   = 35.0f; // Thermal derate threshold in Celsius
        constexpr float TEMP_DERATE_TILT_OFFSET   = 15.0f; // Tilt offset in degrees to shed heat

        // Horizon threshold for night detection (degrees):
        // When sun elevation drops below 0 deg, the system enters low-power night stow
        constexpr float SUN_HORIZON_THRESHOLD_DEG = 0.0f;

        // Minimum ambient lux required to engage optical fine-tuning:
        // On cloudy or overcast days, optical sensors can be misleading, so the tracker
        // relies purely on DS3231 astronomical calculations.
        constexpr float MIN_SUNNY_LUX             = 150.0f;

        // Maximum fine adjustment authority granted to light/UV sensors (Degrees)
        // Bounded to +/- 7.5 deg to prevent false optical reflections from driving the panel off-target
        constexpr float OPTICAL_TRIM_MAX_DEG      = 7.5f;

        // Deadband to prevent micro-jittering and unnecessary servo wear
        constexpr float SERVO_DEADBAND_DEG        = 0.5f;
    }

    // =========================================================================
    // 4b. Feature Flags (Rev 2)
    // =========================================================================
    namespace Features {
        // Light-sensor micro-adjustment (differential optical trim) is no longer part of
        // the main control loop: astronomical + IMU control is accurate enough and the
        // trim only adds servo motion. The function is KEPT in TrackingController and
        // can be re-enabled by setting this flag to true.
        constexpr bool ENABLE_LIGHT_MICROADJUST   = false;

        // Step-and-hold low-power scheduling (Phase 9). OFF by default until the Phase 10 bench
        // tests are done (continuous tracking is easier to debug). Switchable at runtime via
        // BLE command 0x07.
        constexpr bool ENABLE_STEP_HOLD           = false;
    }

    // =========================================================================
    // 4a. Step-and-Hold Low-Power Scheduler (Phase 9)
    // =========================================================================
    // The panel leads the sun so that efficiency (cos of pointing error) goes
    // floor -> 100 % -> floor over each hold, then the MCU sleeps until the RTC alarm.
    namespace StepHold {
        // Efficiency floor eta = cos(theta). 0.95 -> theta = 18.2 deg, ~2.4 h hold.
        constexpr float    FLOOR_EFFICIENCY          = 0.95f;
        constexpr float    FLOOR_EFFICIENCY_LOWBATT  = 0.90f;   // Used while battery is low

        // Hold-time search (sun model is searched forward in SEARCH_STEP_SEC steps)
        constexpr uint32_t MIN_HOLD_SEC              = 300;     // Never hold shorter than this
        constexpr uint32_t MAX_HOLD_SEC              = 7200;    // Cap for cloud / temp / safety checks
        constexpr uint32_t MAX_HOLD_SEC_LOWBATT      = 12000;   // Longer cap in low-battery mode (90 % floor ~ 3.4 h)
        constexpr uint32_t SEARCH_STEP_SEC           = 300;

        // Thermal derate shares the efficiency budget: usable half-sweep = sqrt(theta^2 - d^2)
        constexpr float    DERATE_OFFSET_MAX_DEG     = 10.0f;   // Cap on the tilt-away offset d

        // Night / critical battery
        constexpr float    SUNRISE_ELEV_DEG          = 0.5f;    // Wake when the sun is above this
        constexpr uint32_t NIGHT_MAX_SLEEP_SEC       = 21600;   // Re-check at least every 6 h
        constexpr uint32_t CRITICAL_SLEEP_SEC        = 1800;    // Critical battery: park, sleep 30 min

        // Wake / move / BLE window timing
        constexpr uint32_t WAKE_SETTLE_MS            = 10000;   // 10 s: let sensors sample >= 5 reads so filters stabilize before sleep
        constexpr uint32_t MOVE_TIMEOUT_MS           = 60000;   // Give up waiting for a move
        constexpr uint32_t POST_MOVE_SETTLE_MS       = 1500;    // Mechanical settle before verify
        constexpr uint32_t BLE_WINDOW_MS             = 60000;   // BLE advertising window after each move
        constexpr uint32_t BLE_CONNECTED_IDLE_MS     = 15000;   // Stay awake this long after the Pi disconnects

        // Watchdog policy: the nRF52 WDT cannot be stopped, so sleep in short slices and kick
        // between them. Must be well below the 5 s watchdog timeout.
        constexpr uint32_t WDT_SLEEP_SLICE_MS        = 1000;
        constexpr uint32_t ALARM_MIN_SLEEP_MS        = 10000;   // Ignore an RTC alarm pin that is LOW sooner than this (stuck pin guard)

        // Bench convenience: do not sleep while a USB serial terminal is open
        constexpr bool     STAY_AWAKE_WHILE_USB      = true;

        // IMU verification of the finished move. Needs the Phase 10 mounting-offset
        // calibration first, so OFF by default.
        constexpr bool     IMU_VERIFY_ENABLED        = false;
        constexpr uint8_t  IMU_VERIFY_RETRIES        = 1;       // Re-command once, then park

        // Phase 9b: 15-Minute Position Assurance Check during sleep
        // Every 15 minutes during a long hold, the MCU briefly wakes up, samples the IMU,
        // compares (current IMU tilt vs last recorded tilt vs current target), and corrects
        // the panel (Servo 1 Yaw first, then Servo 2 Tilt) before returning to sleep.
        constexpr bool     POSITION_CHECK_ENABLED       = true;
        constexpr uint32_t CHECK_INTERVAL_DAY_SEC       = 900;   // 15 minutes during daytime holds
        constexpr uint32_t CHECK_INTERVAL_NIGHT_SEC     = 3600;  // 60 minutes during night stow
        constexpr uint32_t PRE_SUNRISE_CHECK_LEAD_SEC   = 900;   // 15 min before sunrise pre-check
        constexpr float    CHECK_TILT_TOLERANCE_DEG     = 3.0f;  // Max allowed discrepancy before re-asserting servos

        constexpr uint32_t SERVO_POWER_STARTUP_MS    = 50;      // Settling time after the power gate closes
    }

    // =========================================================================
    // 4c. Power & Battery (INA260 + BQ25185 board BAT pin)
    // =========================================================================
    namespace Power {
        // Battery divider: 100k / 100k -> Vbat = Vpin * 2.0
        constexpr float BATTERY_DIVIDER_RATIO     = 2.0f;
        constexpr float ADC_REFERENCE_V           = 3.3f;   // nRF52840 ADC full scale (VDD)
        constexpr uint8_t ADC_RESOLUTION_BITS     = 12;
        constexpr uint8_t ADC_SAMPLES_AVERAGED    = 8;      // Averaging to reduce noise

        // 1S Li-ion thresholds
        constexpr float BATTERY_LOW_V             = 3.50f;  // Enter power-saving behaviour
        constexpr float BATTERY_CRITICAL_V        = 3.30f;  // Stow panel and sleep
        constexpr float BATTERY_FULL_V            = 4.15f;  // Treated as 'full' (charger tapering)

        // Charging inference (no status pin assumed): panel must be producing at least this
        // much power AND the battery must not be full.
        constexpr float CHARGE_MIN_PANEL_MW       = 50.0f;
    }

    // =========================================================================
    // 4d. AS7343 Spectral Sensor Settings
    // =========================================================================
    namespace Spectral {
        // Integration time per cycle = (ATIME+1) * (ASTEP+1) * 2.78 us.
        // 29 / 599 gives ~50 ms per cycle; 18-channel mode runs 3 cycles (~150 ms per frame).
        constexpr uint8_t  ATIME                  = 29;
        constexpr uint16_t ASTEP                  = 599;

        // Gain codes follow the Adafruit enum (0 = 0.5x, 1 = 1x, 2 = 2x, ... 9 = 256x).
        // Direct sun is very bright, so start low and let auto-ranging raise it in shade.
        // Note: At ATIME=29, ASTEP=599, hardware max full-scale count = (29+1)*(599+1) = 18000.
        constexpr uint8_t  GAIN_START_INDEX       = 2;      // 2x
        constexpr uint8_t  GAIN_MIN_INDEX         = 0;      // 0.5x
        constexpr uint8_t  GAIN_MAX_INDEX         = 9;      // 256x
        constexpr uint16_t LOW_SIGNAL_COUNTS      = 500;    // Raise gain if peak is below this
        constexpr uint16_t HIGH_SIGNAL_COUNTS     = 14000;  // Lower gain if peak approaches 18000 ceiling
        constexpr uint16_t FULL_SCALE_COUNTS      = 17999;  // Clipped at 18000 digital ceiling
    }

    // =========================================================================
    // 4e. Edge Impulse ML Classifier Settings (p769 v1.0.2, 5 classes)
    // =========================================================================
    namespace ML {
        // Minimum probability required to act on a classification decision
        constexpr float MIN_CONFIDENCE_THRESHOLD    = 0.50f;

        // Normalize AS7343 raw spectral counts by gain multiplier (raw / gain_x)
        // to match edge_impulse_collector.py (normalize_gain = True) training data
        constexpr bool  NORMALIZE_SPECTRAL_BY_GAIN  = true;

        // Automatically use ML "Overcast" (low-light) vs "Sun" (normal sunlight)
        // to trigger power saving (wider deadband / extended step-hold) vs active tracking
        constexpr bool  ENABLE_ML_POWER_POLICY      = true;
    }

    // =========================================================================
    // 4f. Phase 9b Steps 4 & 5: Flash Persistence, Safe Tilt Probe & Compass Homing
    // =========================================================================
    namespace Homing {
        // Physical IMU mounting on the solar panel (matches hardware photo):
        //   +Y points DOWN when panel is VERTICAL (elevation = 0 deg)
        //   +Z points OUTWARD from front solar face (panel normal)
        //   +X points LEFT along the horizontal tilt hinge axis
        // When true:  panelElevationDeg = atan2(az, -ay) * 180/PI  (0=vertical, 90=flat, 180=flipped)
        // When false: legacy atan2(-ax, sqrt(ay^2 + az^2))
        constexpr bool     IMU_MOUNT_Y_DOWN_Z_FRONT      = true;

        // Magnetic declination for site (Toronto: ~ -10.5 deg; true_yaw = mag_yaw + declination)
        constexpr float    MAG_DECLINATION_DEG           = -10.5f;

        // Gear-safe initial tilt probe (2-3 deg only!) to verify direction & free motion
        // before attempting any larger move. Aborts immediately if IMU sees < MIN_DELTA.
        constexpr float    TILT_PROBE_STEP_DEG           = 2.5f;   // Tiny 2.5 deg initial nudge
        constexpr float    TILT_PROBE_MIN_DELTA_DEG      = 0.4f;   // Abort if panel moved less than this
        constexpr uint16_t TILT_PROBE_SETTLE_MS          = 450;    // Settle time after probe nudge
        constexpr float    TILT_HOME_STEP_DEG            = 5.0f;   // Max closed-loop step toward vertical
        constexpr float    TILT_VERTICAL_TARGET_DEG      = 0.0f;   // Panel vertical (Y pointing down)
        constexpr float    TILT_VERTICAL_TOL_DEG         = 2.5f;   // Stop stepping once within +/- 2.5 deg
        constexpr float    HOMING_SLEW_DEG_PER_SEC       = 15.0f;  // Slow, gentle slew speed during homing

        // Compass yaw sweep (panel vertical, tilt = 0 deg -> horizontal plane is X-Z)
        constexpr float    YAW_SWEEP_MIN_DEG             = 15.0f;  // Clear of 0 deg hard stop
        constexpr float    YAW_SWEEP_MAX_DEG             = 165.0f; // Clear of 180 deg hard stop
        constexpr uint8_t  YAW_SWEEP_STEPS               = 11;     // ~15 deg servo (~30 deg panel) per step
        constexpr uint8_t  YAW_SWEEP_MAG_SAMPLES         = 20;     // Averaged samples per step (servos detached)
        constexpr uint16_t YAW_SWEEP_SETTLE_MS           = 200;    // Wait after servo detach before sampling mag

        // Compass circle-fit quality gates
        constexpr float    MAG_MAX_RESIDUAL_RATIO        = 0.15f;  // RMS residual < 15% of radius
        constexpr float    MAG_MIN_RADIUS_UT             = 8.0f;   // Toronto horizontal field ~18 uT
        constexpr float    MAG_MAX_RADIUS_UT             = 35.0f;
        constexpr float    MAG_MAX_DIP_SPREAD_DEG        = 6.0f;   // Vertical component constancy check

        // Home pose after commissioning: East / vertical (panel yaw 90 deg -> pan servo 45 deg, tilt 0 deg)
        constexpr float    HOME_EAST_PANEL_YAW_DEG       = 90.0f;

        // Flash wear-leveling: minimum servo movement (deg) before writing a new rotating flash slot
        constexpr float    FLASH_SAVE_MIN_DELTA_DEG      = 1.0f;

        // If true, runs safe commissioning automatically on first boot when flash has no valid record.
        // Keep false on bench until servos & 5V rail are ready; trigger manually with Serial "home" or BLE cmd 0x08.
        constexpr bool     AUTO_COMMISSION_ON_FIRST_BOOT = false;
    }

    // =========================================================================
    // 4g. Phase 11: Fixed-Path Demonstration & 3-Singularity Avoidance Test Mode
    // =========================================================================
    namespace Demo {
        // Compile-time default (can be toggled live via BLE cmd 0x09 or Serial "demo on" / "demo off")
        constexpr bool     ENABLE_ON_BOOT                = false;

        // Daytime waypoint sleep / hold duration (10-20s requirement -> 15s default)
        constexpr uint32_t STEP_SLEEP_MS                 = 15000;

        // End-of-cycle Night Home sleep duration (~1 min requirement -> 60s default)
        constexpr uint32_t NIGHT_SLEEP_MS                = 60000;

        // Safety timeout per sequenced move (Servo 1 Yaw first -> Servo 2 Tilt second)
        constexpr uint32_t MOVE_TIMEOUT_MS               = 20000;

        // Night Home target at the end of the demo cycle (East / Vertical: Panel Yaw 90, Elev 0)
        constexpr float    NIGHT_HOME_PANEL_YAW_DEG      = 90.0f;
        constexpr float    NIGHT_HOME_PANEL_ELEV_DEG     = 0.0f;
    }

    // =========================================================================
    // 5. Non-Blocking Scheduled Task Intervals (Milliseconds)
    // =========================================================================
    namespace Intervals {
        constexpr uint32_t SERVO_UPDATE_MS    = 20;     // 50 Hz: Servo motion smoothing loop
        constexpr uint32_t IMU_UPDATE_MS      = 50;     // 20 Hz: Panel attitude feedback
        constexpr uint32_t LIGHT_UPDATE_MS    = 200;    // 5 Hz:  Ambient light & optical fine-tuning
        constexpr uint32_t RTC_UPDATE_MS      = 1000;   // 1 Hz:  Real-time clock reading
        constexpr uint32_t SUN_CALC_MS        = 5000;   // 0.2 Hz: Astronomical sun-path ephemeris
        constexpr uint32_t TEMP_UPDATE_MS     = 2000;   // 0.5 Hz: Temperature & derating evaluation
        constexpr uint32_t TELEMETRY_PRINT_MS = 1000;   // 1 Hz:  USB Serial console diagnostics
        constexpr uint32_t BLE_UPDATE_MS      = 100;    // 10 Hz: BLE GATT notification stream to Pi 4
        constexpr uint32_t POWER_UPDATE_MS    = 1000;   // 1 Hz:  INA260 + battery voltage
        constexpr uint32_t SPECTRAL_UPDATE_MS = 2000;   // 0.5 Hz: AS7343 frame (blocking ~150 ms)
        constexpr uint32_t ML_UPDATE_MS       = 2000;   // 0.5 Hz: Edge Impulse 5-class inference
    }

    // =========================================================================
    // 6. I2C Device Addresses (7-Bit Standard)
    // =========================================================================
    namespace I2C {
        constexpr uint8_t DS3231_RTC_ADDR     = 0x68; // Precision Real-Time Clock (if fitted)
        constexpr uint8_t INA260_ADDR         = 0x40; // INA260 power monitor (Adafruit default, A0/A1 = GND)
        constexpr uint8_t AS7343_ADDR         = 0x39; // AS7343 14-channel spectral sensor (external bus)
        constexpr uint8_t APDS9960_ADDR       = 0x39; // Ambient Light / RGB (onboard, separate internal bus)
        constexpr uint8_t HTS221_TEMP_ADDR    = 0x5F; // Temperature & Humidity (Nano 33 BLE Rev 1)
        constexpr uint8_t HS3003_TEMP_ADDR    = 0x44; // Temperature & Humidity (Nano 33 BLE Rev 2)
        constexpr uint8_t LSM9DS1_ACC_GYRO    = 0x6B; // IMU Accelerometer & Gyroscope
        constexpr uint8_t LSM9DS1_MAG         = 0x1E; // IMU Magnetometer
        constexpr uint8_t LTR390_UV_ADDR      = 0x53; // Optional external UV Sensor
    }
}
