#pragma once

#include <Arduino.h>
#include "Config.h"
#include "Types.h"
#include "HoldPlanner.h"

/**
 * @brief RAM-backed pose record and 15-minute position assurance helper (Phase 9b)
 *
 * Works together with HoldPlanner and StepHold:
 *   1. Before entering sleep (at the end of SH_SETTLE), records:
 *        - Last commanded/settled Servo 1 (Pan) and Servo 2 (Tilt) angles
 *        - Expected panel elevation and baseline IMU pitch reading
 *        - Timestamp of the record
 *   2. Upon waking for a 15-minute check (SH_CHECK_WAKE), compares:
 *        - Current IMU pitch (measured after wake settle)
 *        - Last recorded pose before sleep
 *        - Current active target pose
 *      and returns a HoldPlanner::CheckDecision (CHECK_OK, CHECK_REASSERT, or CHECK_MOVE_TO_TARGET).
 */
struct RecordedPose {
    float    panServoDeg;       // Servo 1 (Yaw/Pan) angle recorded before sleep
    float    tiltServoDeg;      // Servo 2 (Tilt) angle recorded before sleep
    float    imuPitchDeg;       // IMU pitch reading recorded before sleep
    bool     imuWasValid;       // Whether the IMU reading was valid when recorded
    uint32_t timestampMs;       // millis() when the pose was recorded
    bool     valid;             // True once at least one pose has been recorded
    uint16_t disturbanceCount;  // Cumulative count of 15-min check corrections
};

/**
 * @brief Pre-sleep snapshot of both raw and filtered sensor outputs
 * Ensures neither raw nor filtered sensor states start from 0 after sleep.
 */
struct RecordedSensorSnapshot {
    OpticalReading     rawOptics;
    ThermalReading     rawThermal;
    PowerReading       rawPower;
    BatteryReading     rawBattery;
    SpectralReading    rawSpectral;
    FilteredSensorData filtered;
    MLInferenceResult  ml;
    uint32_t           timestampMs;
    bool               valid;
};

class PositionGuard {
public:
    PositionGuard();

    /**
     * @brief Record the current settled servo and IMU pose before entering sleep
     * @param panServoDeg  Current Servo 1 (Pan/Yaw) angle in degrees
     * @param tiltServoDeg Current Servo 2 (Tilt) angle in degrees
     * @param imu          Current IMU attitude reading
     */
    void recordPose(float panServoDeg, float tiltServoDeg, const IMUAttitude &imu);

    /**
     * @brief Store both raw and filtered sensor readings before sleep so filter state never resets to 0
     */
    void recordSensorData(const SystemTelemetry &telemetry);

    /**
     * @brief Evaluate current position against recorded pose and current target
     * @param currentImu       Fresh IMU reading taken after wake settle
     * @param targetPanDeg     Current target Servo 1 (Pan/Yaw) angle in degrees
     * @param targetTiltDeg    Current target Servo 2 (Tilt) angle in degrees
     * @param outMeasuredPitch Populated with the pitch angle used for comparison
     * @param outExpectedPitch Populated with the expected pitch angle
     */
    HoldPlanner::CheckDecision verify(const IMUAttitude &currentImu,
                                      float targetPanDeg,
                                      float targetTiltDeg,
                                      float &outMeasuredPitch,
                                      float &outExpectedPitch);

    /** @brief Clear the current pose record (e.g. when leaving Step-and-Hold) */
    void clear();

    /**
     * @brief Phase 9b Step 5: Gear-safe startup homing & compass yaw commissioning
     *   1. Starts with a tiny 2.5 deg tilt probe (aborts immediately if no motion -> protects gears)
     *   2. Closed-loop incremental step to panel vertical (0 deg, +Y pointing down)
     *   3. Detached-servo compass yaw sweep (15..165 deg) with Kasa X-Z hard-iron circle fit
     *   4. Moves to East / vertical home and saves calibration + pose to FlashStore (CRC-32)
     * @return true if tilt homing completed safely (compass fallback still returns true with flag)
     */
    bool runCommissioning(SystemTelemetry &telemetry);

    const RecordedPose &getRecord() const { return m_record; }
    const RecordedSensorSnapshot &getSensorSnapshot() const { return m_sensorSnapshot; }
    uint16_t getDisturbanceCount() const  { return m_record.disturbanceCount; }

private:
    RecordedPose           m_record;
    RecordedSensorSnapshot m_sensorSnapshot;
};

extern PositionGuard g_positionGuard;

