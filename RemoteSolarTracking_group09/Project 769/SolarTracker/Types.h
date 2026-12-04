#pragma once

#include <Arduino.h>

/**
 * @brief System operational tracking states
 */
enum TrackingMode : uint8_t {
    TRACKING_MODE_INIT = 0,
    TRACKING_MODE_STANDBY,            // System idle or waiting for valid time/sensors
    TRACKING_MODE_ASTRONOMICAL,       // Primary: Pure DS3231 + Sun path calculations
    TRACKING_MODE_HYBRID,             // Primary Sun path + fine optical trim
    TRACKING_MODE_THERMAL_DERATE,     // Temp >= 25C: Angle altered to reduce panel heat
    TRACKING_MODE_PARKED_NIGHT,       // Sun below horizon: stowed in flat/safe position
    TRACKING_MODE_MANUAL,             // Manual override via BLE or Serial
    TRACKING_MODE_STEP_HOLD,          // Phase 9: holding a planned step (MCU sleeps between steps)
    TRACKING_MODE_DEMO                // Phase 11: Fixed-path demonstration & 3-singularity test loop
};

/**
 * @brief RTC Date & Time Representation
 */
struct SystemDateTime {
    uint16_t year;
    uint8_t  month;
    uint8_t  day;
    uint8_t  hour;
    uint8_t  minute;
    uint8_t  second;
    bool     isValid;
};

/**
 * @brief Solar Ephemeris Calculation Output
 */
struct SolarPosition {
    float azimuthDeg;     // 0 = North, 90 = East, 180 = South, 270 = West
    float elevationDeg;   // 0 = Horizon, 90 = Zenith
    float zenithDeg;      // 90 - elevationDeg
    bool  isSunAboveHorizon;
    bool  isValid;
};

/**
 * @brief IMU Orientation (LSM9DS1 attached to solar panel)
 */
struct IMUAttitude {
    float pitchDeg;       // Panel elevation angle in degrees
    float rollDeg;        // Panel tilt/cross-axis in degrees
    float yawDeg;         // Compass heading / azimuth relative
    float accelX;
    float accelY;
    float accelZ;
    float gyroX;
    float gyroY;
    float gyroZ;
    bool  isValid;
};

/**
 * @brief Optical Sensor Readings (APDS9960 + Extensible UV / Photodiodes)
 */
struct OpticalReading {
    float ambientLux;         // APDS9960 ambient illuminance
    uint16_t rawClear;        // Raw clear photodiode channel
    uint16_t rawRed;
    uint16_t rawGreen;
    uint16_t rawBlue;
    float uvIndex;            // Optional LTR390/AS7331 or converted UV reading
    float diffAzimuth;        // Normalized optical gradient for fine azimuth trim (-1.0 to +1.0)
    float diffElevation;      // Normalized optical gradient for fine elevation trim (-1.0 to +1.0)
    bool  isSunny;            // True if light level exceeds minimum tracking threshold
    bool  isValid;
};

/**
 * @brief Temperature Readings (HTS221 / HS3003)
 */
struct ThermalReading {
    float panelTempC;         // Panel surface or enclosure temp
    float ambientTempC;       // Ambient temperature
    float relativeHumidity;   // Relative humidity %
    bool  isOverheating;      // Flag set when panelTempC >= threshold (e.g. 25.0 C)
    bool  isValid;
};

/**
 * @brief Dual-Axis Servo Command & Feedback Angles
 */
struct ServoState {
    float panTargetDeg;       // Azimuth target (0 - 180)
    float tiltTargetDeg;      // Elevation target (0 - 90 or configured range)
    float panCurrentDeg;      // Current smoothed angle
    float tiltCurrentDeg;     // Current smoothed angle
    bool  isMoving;
    bool  isAttached;
};

/**
 * @brief Solar panel electrical readings from the INA260 (Rev 2)
 * The INA260 sits between the solar panel and the BQ25185 charger input,
 * so these values describe what the panel itself is producing.
 */
struct PowerReading {
    float busVoltageV;        // Panel-side bus voltage in Volts
    float currentMA;          // Panel current in milliamps (signed; + = into charger)
    float powerMW;            // Panel power in milliwatts (hardware computed)
    bool  isValid;
};

/**
 * @brief 18650 battery status (read from the BQ25185 board BAT pin via divider)
 * The BQ25185 board is only confirmed to have status LEDs, so charging state
 * is INFERRED from panel power + battery voltage rather than read from a pin.
 */
struct BatteryReading {
    float voltageV;           // Battery voltage in Volts
    bool  isLow;              // Below low-battery threshold (switch to power-saving)
    bool  isCritical;         // Below critical threshold (stow and sleep)
    bool  isChargingInferred; // Heuristic: panel producing power and battery not full
    bool  isValid;
};

/**
 * @brief Index of each of the 14 AS7343 channels in SpectralReading::channels[]
 * Wavelengths are the nominal centre of each filter.
 */
enum SpectralChannel : uint8_t {
    SPEC_F1_405NM = 0,
    SPEC_F2_425NM,
    SPEC_F3_475NM,
    SPEC_F4_515NM,
    SPEC_F5_550NM,
    SPEC_F6_640NM,
    SPEC_F7_690NM,
    SPEC_F8_745NM,
    SPEC_FZ_450NM,
    SPEC_FY_555NM,
    SPEC_FXL_600NM,
    SPEC_NIR_855NM,
    SPEC_CLEAR_A,             // Broadband clear (VIS) photodiode, first copy
    SPEC_CLEAR_B,             // Broadband clear (VIS) photodiode, second copy
    SPEC_CHANNEL_COUNT        // = 14
};

/**
 * @brief Raw AS7343 14-channel spectral readings (Rev 2)
 * Raw ADC counts only; no analysis yet. The gain is stored so that readings
 * taken at different (auto-ranged) gains can be normalised later, e.g. by ML.
 */
struct SpectralReading {
    uint16_t channels[SPEC_CHANNEL_COUNT];
    uint8_t  gainIndex;       // AS7343 gain setting code used (0 = 0.5x, 1 = 1x, 2 = 2x ... )
    uint16_t flickerHz;       // AS7343 hardware flicker frequency (0, 100, or 120 Hz)
    uint8_t  flickerStatus;   // Raw AS7343 FD_STATUS (0xE3) register byte
    bool     isSaturated;     // True if any channel hit the ADC limit
    bool     isValid;
};

/**
 * @brief System Error / Alert Bitmask Flags
 */
namespace ErrorFlags {
    constexpr uint32_t ERR_NONE               = 0;
    constexpr uint32_t ERR_IMU_PITCH_MISMATCH = (1 << 0); // Panel attitude deviates from servo command
    constexpr uint32_t ERR_I2C_BUS_FAULT      = (1 << 1); // I2C communication failure / recovery triggered
    constexpr uint32_t ERR_RTC_LOST_POWER     = (1 << 2); // RTC backup battery failed / time reset
    constexpr uint32_t ERR_WATCHDOG_RESET     = (1 << 3); // Previous reboot caused by hardware watchdog timeout
    constexpr uint32_t ERR_SENSOR_OFFLINE     = (1 << 4); // One or more required sensors unresponsive
    constexpr uint32_t ERR_POWER_MON_OFFLINE  = (1 << 5); // INA260 power monitor not responding
    constexpr uint32_t ERR_BATTERY_LOW        = (1 << 6); // Battery below low threshold
    constexpr uint32_t ERR_BATTERY_CRITICAL   = (1 << 7); // Battery below critical threshold
    constexpr uint32_t ERR_SPECTRAL_OFFLINE   = (1 << 8); // AS7343 spectral sensor not responding
    constexpr uint32_t ERR_POSITION_DRIFT     = (1 << 9); // 15-min check detected panel moved during sleep
    constexpr uint32_t ERR_COMPASS_UNRELIABLE = (1 << 10); // Compass sweep failed quality gates (fell back to assembly zero)
    constexpr uint32_t ERR_HOMING_ABORTED     = (1 << 11); // Startup tilt probe detected no motion / stall (gear protection)
}

/**
 * @brief Filtered sensor telemetry (EMA + 5-tap FIR LayeredComplementaryFilter)
 * Raw sensor readings in SystemTelemetry are preserved untouched for Edge Impulse ML input;
 * FilteredSensorData holds the smoothed equivalents transmitted to the Raspberry Pi and saved before sleep.
 */
struct FilteredSensorData {
    float    panelTempC;
    float    relativeHumidity;
    float    ambientLux;
    uint16_t apdsRed;
    uint16_t apdsGreen;
    uint16_t apdsBlue;
    uint16_t apdsClear;
    float    busVoltageV;
    float    currentMA;
    float    powerMW;
    float    batteryVoltageV;
    uint16_t spectralChannels[SPEC_CHANNEL_COUNT]; // Filtered 14 AS7343 channels (Flicker Hz kept raw)
    bool     isValid;
};

/**
 * @brief Edge Impulse ML Weather / Lighting Classification Labels (p769 v1.0.2)
 * Order matches ei_classifier_inferencing_categories in model_variables.h:
 *   0: "Artificial light"
 *   1: "Indoor"
 *   2: "No light"
 *   3: "Overcast" (low-light outdoor environment -> triggers power saving)
 *   4: "Sun"      (normal sunlight environment   -> triggers active solar tracking)
 */
enum MLClass : uint8_t {
    ML_CLASS_ARTIFICIAL_LIGHT = 0,
    ML_CLASS_INDOOR           = 1,
    ML_CLASS_NO_LIGHT         = 2,
    ML_CLASS_OVERCAST         = 3,
    ML_CLASS_SUN              = 4,
    ML_CLASS_COUNT            = 5,
    ML_CLASS_UNKNOWN          = 255
};

/**
 * @brief Edge Impulse ML Classifier Output State (5 classes)
 * Computed from raw sensor readings (APDS-9960 + AS7343 14-ch/Flicker + INA260 + BQ25185 + HS3003).
 */
struct MLInferenceResult {
    float   scores[ML_CLASS_COUNT]; // Probability (0.0 - 1.0) for [Artificial, Indoor, No light, Overcast, Sun]
    uint8_t predictedClass;         // Winning MLClass index (0..4, or ML_CLASS_UNKNOWN = 255)
    float   confidence;             // Probability of winning class (0.0 - 1.0)
    bool    isSunCondition;         // True when "Sun" dominates -> normal active solar tracking
    bool    isPowerSaveCondition;   // True when "Overcast" (or No light/Indoor/Artificial) -> save power
    bool    isValid;
};

/**
 * @brief Overall Telemetry State Package
 */
struct SystemTelemetry {
    uint32_t timestampMs;
    TrackingMode mode;
    SystemDateTime dateTime;
    SolarPosition sun;
    IMUAttitude imu;
    OpticalReading optics;
    ThermalReading thermal;
    ServoState servo;
    float batteryVoltage;
    uint32_t errorFlags;
    PowerReading power;          // Rev 2: Raw INA260 panel V / I / P (for ML)
    BatteryReading battery;      // Rev 2: Raw battery voltage & inferred charge state (for ML)
    SpectralReading spectral;    // Rev 2: Raw AS7343 14-channel counts + Flicker Hz (for ML)
    FilteredSensorData filtered; // Smoothed sensor outputs (sent to Pi & saved before sleep)
    MLInferenceResult ml;        // Edge Impulse v1.0.2 5-class weather/light inference outputs
};
