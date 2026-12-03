/**
 * @file TrackingController.cpp
 * @brief Hybrid Solar Tracking & Thermal Derating Control Engine
 * 
 * CONTROL HIERARCHY & DECISION ENGINE:
 * 
 * 1. Mode 0: Manual Override
 *    - If commanded by Raspberry Pi / BLE, tracker bypasses autonomous algorithms
 *      and drives directly to the specified pan/tilt angles.
 * 
 * 2. Mode 1: Night-Time Stow (Sun below horizon)
 *    - When solar elevation <= 0°, the sun has set. The tracker automatically parks
 *      flat (Tilt = 0°, Pan = 90° South) to minimize mechanical wind load.
 * 
 * 3. Mode 2: Primary Astronomical Tracking (Sun-Path Ephemeris)
 *    - Uses real-time clock (DS3231) + geographic coordinates to compute target
 *      solar azimuth and elevation. Immune to clouds, rain, or overcast conditions.
 * 
 * 4. Mode 3: Thermal Derating Protection (Panel Temp >= 25°C)
 *    - Photovoltaic physics: Silicon solar cells exhibit a negative temperature coefficient
 *      (~ -0.4%/°C above 25°C STC). As cell temperature rises, voltage and power output degrade.
 *    - When panel temperature reaches or exceeds 25°C, the controller applies an intentional
 *      tilt offset (+15°). This tilts the panel away from normal incident radiation, reducing
 *      heat absorption, shedding excess heat, and preserving cell lifespan and efficiency.
 * 
 * 5. Mode 4: Optical Fine-Tuning Trim (Sunny conditions, Lux >= 150)
 *    - On clear days when thermal derating is not active, differential light readings from
 *      APDS9960 / Photodiodes apply micro-trim adjustments (within +/- 7.5°) to track peak irradiance.
 * 
 * 6. Closed-Loop IMU Verification (LSM9DS1)
 *    - Compares commanded servo tilt against measured physical pitch from the panel's IMU.
 *    - Detects mechanical binding, physical obstructions, or servo stalls.
 */

#include "TrackingController.h"
#include "Kinematics.h"
#include "StepHold.h"
#include <math.h>

// Global tracking controller singleton instance
TrackingController g_trackingController;

TrackingController::TrackingController()
    : m_manualMode(false),
      m_parkOverride(false),
      m_manualPan(Config::Servos::PARK_PAN_DEG),
      m_manualTilt(Config::Servos::PARK_TILT_DEG),
      m_opticalTrimEnabled(Config::Features::ENABLE_LIGHT_MICROADJUST), // Rev 2: off by default
      m_thermalDerateEnabled(true),
      m_lastPitchDiscrepancy(0.0f),
      m_lastRollDiscrepancy(0.0f) {
}

/**
 * @brief Helper utility to clamp a value between minimum and maximum bounds
 */
float TrackingController::clamp(float value, float minVal, float maxVal) {
    if (value < minVal) return minVal;
    if (value > maxVal) return maxVal;
    return value;
}

/**
 * @brief Initializes tracking controller states and default feature flags
 */
void TrackingController::begin() {
    m_manualMode           = false;
    m_parkOverride         = false;
    // Rev 2: light micro-adjustment is no longer used in the main loop. The logic below is
    // kept intact and can be re-enabled via Config::Features or the BLE toggle command.
    m_opticalTrimEnabled   = Config::Features::ENABLE_LIGHT_MICROADJUST;
    m_thermalDerateEnabled = true;
}

/**
 * @brief Engages or disengages manual override mode
 * @param enable If true, overrides autonomous tracking
 * @param manualPan Commanded horizontal pan angle in degrees
 * @param manualTilt Commanded vertical tilt angle in degrees
 */
void TrackingController::setManualOverride(bool enable, float manualPan, float manualTilt) {
    m_manualMode = enable;
    if (enable) m_parkOverride = false;
    m_manualPan  = clamp(manualPan, Config::Servos::PAN_MIN_DEG, Config::Servos::PAN_MAX_DEG);
    m_manualTilt = clamp(manualTilt, Config::Servos::TILT_MIN_DEG, Config::Servos::TILT_MAX_DEG);
}

/**
 * @brief Retrieves tracking error between commanded servo position and measured IMU orientation
 * @param outPitchDiscrepancy Tilt error in degrees (|commanded_tilt - imu_pitch|)
 * @param outRollDiscrepancy Panel roll cross-axis tilt in degrees
 */
void TrackingController::getOrientationDiscrepancy(float &outPitchDiscrepancy, float &outRollDiscrepancy) const {
    outPitchDiscrepancy = m_lastPitchDiscrepancy;
    outRollDiscrepancy  = m_lastRollDiscrepancy;
}

/**
 * @brief Main periodic decision cycle (Called at 5 Hz from scheduler)
 * Evaluates telemetry inputs and computes final target angles for the servo controller.
 * @param telemetry Reference to master system telemetry container
 */
void TrackingController::update(SystemTelemetry &telemetry) {
    // -------------------------------------------------------------------------
    // Level 1: Manual Mode Override
    // -------------------------------------------------------------------------
    if (m_manualMode) {
        telemetry.mode = TRACKING_MODE_MANUAL;
        g_servoController.setTargetAngles(m_manualPan, m_manualTilt);
        return;
    }

    // -------------------------------------------------------------------------
    // Level 2: Maintenance Park Override or Night-Time Stow / Park Mode
    // -------------------------------------------------------------------------
    // Holds parked when user latches Maintenance Park, when StepHold requests park, or at night.
    if (m_parkOverride || g_stepHold.wantsPark() || !telemetry.sun.isValid || !telemetry.sun.isSunAboveHorizon) {
        telemetry.mode = TRACKING_MODE_PARKED_NIGHT;
        g_servoController.park();
        return;
    }

    // -------------------------------------------------------------------------
    // Level 3: Primary Astronomical Tracking (Sun-Path Calculation)
    // -------------------------------------------------------------------------
    // Desired panel normal = sun direction (Phase 8). Azimuth/elevation are kept in PANEL space
    // here; Kinematics converts them to servo angles (1:2 yaw gear, branch choice, DLS, seam).
    float targetPan  = telemetry.sun.azimuthDeg;   // Panel yaw, clockwise from North
    float targetTilt = clamp(telemetry.sun.elevationDeg, 0.0f, 90.0f); // Panel elevation

    TrackingMode activeMode = TRACKING_MODE_ASTRONOMICAL;

    // -------------------------------------------------------------------------
    // Level 3b: Step-and-Hold plan (Phase 9)
    // -------------------------------------------------------------------------
    // The planner already chose a target that LEADS the sun and already applied the capped
    // thermal derate offset inside its efficiency budget, so derate / trim are skipped here.
    if (g_stepHold.hasPlan()) {
        activeMode = TRACKING_MODE_STEP_HOLD;
        targetPan  = g_stepHold.planTargetAzDeg();
        targetTilt = g_stepHold.planTargetElDeg();
    }
    // -------------------------------------------------------------------------
    // Level 4: Thermal Derating Protection (Panel Temp >= 25°C)
    // -------------------------------------------------------------------------
    // Photovoltaic cells experience power degradation when overheated.
    // By offsetting the tilt angle away from normal incidence (by 15°),
    // incident radiation drops by cos(15°) ~ 96.6% with substantial convective cooling.
    else if (m_thermalDerateEnabled && telemetry.thermal.isValid && telemetry.thermal.isOverheating) {
        activeMode = TRACKING_MODE_THERMAL_DERATE;
        targetTilt = clamp(targetTilt + Config::Tracking::TEMP_DERATE_TILT_OFFSET, 0.0f, 90.0f);
    }
    // -------------------------------------------------------------------------
    // Level 5: Optical Fine-Tuning Trim (Sunny Conditions)
    // -------------------------------------------------------------------------
    // If conditions are sunny (lux >= 150, and ML classifies "Sun" when valid) and not in
    // thermal derate mode, apply bounded differential light trim for peak irradiance alignment.
    else if (m_opticalTrimEnabled && telemetry.optics.isValid && telemetry.optics.isSunny &&
             (!telemetry.ml.isValid || telemetry.ml.isSunCondition)) {
        activeMode = TRACKING_MODE_HYBRID;

        // Apply bounded optical trim from differential light readings (+/- 7.5 deg max)
        float trimPan  = telemetry.optics.diffAzimuth   * Config::Tracking::OPTICAL_TRIM_MAX_DEG;
        float trimTilt = telemetry.optics.diffElevation * Config::Tracking::OPTICAL_TRIM_MAX_DEG;

        targetPan  = targetPan + trimPan;
        targetTilt = clamp(targetTilt + trimTilt, 0.0f, 90.0f);
    }

    // -------------------------------------------------------------------------
    // Level 6: Closed-Loop IMU Attitude Verification
    // -------------------------------------------------------------------------
    // Compare physical panel tilt measured by the LSM9DS1 against demanded servo angle.
    if (telemetry.imu.isValid) {
        // With IMU_MOUNT_Y_DOWN_Z_FRONT = true, atan2(az, -ay) already spans 0..180 deg directly.
        // Only the legacy mount formula folds elevation > 90 deg back to 180 - e.
        float panelElev = Kinematics::servoToElev(telemetry.servo.tiltCurrentDeg);
        float expectedPitch = (!Config::Homing::IMU_MOUNT_Y_DOWN_Z_FRONT && panelElev > 90.0f)
                                  ? (180.0f - panelElev)
                                  : panelElev;
        m_lastPitchDiscrepancy = fabs(telemetry.imu.pitchDeg - expectedPitch);
        m_lastRollDiscrepancy  = fabs(telemetry.imu.rollDeg);

        // Discrepancy Alert: If servo is stationary but physical angle deviates by > 20°,
        // flag an alert indicating a mechanical obstruction, stall, or belt slip.
        constexpr float MAX_ALLOWED_DISCREPANCY_DEG = 20.0f;
        if (!telemetry.servo.isMoving && m_lastPitchDiscrepancy > MAX_ALLOWED_DISCREPANCY_DEG) {
            telemetry.errorFlags |= ErrorFlags::ERR_IMU_PITCH_MISMATCH;
        } else {
            telemetry.errorFlags &= ~ErrorFlags::ERR_IMU_PITCH_MISMATCH;
        }
    }

    // -------------------------------------------------------------------------
    // Level 7: Dispatch Target Angles to Servo Controller
    // -------------------------------------------------------------------------
    telemetry.mode = activeMode;

    // Kinematics: branch selection (flip), unwrapped yaw, keyhole offset, DLS damping and dead zone.
    // Returns false when the error is inside the dead zone, in which case the servos hold.
    // Power-saving policy: when battery is low OR Edge Impulse ML detects Overcast / low-light
    // ("Overcast", "No light", "Indoor", "Artificial light" vs "Sun"), widen the deadband so
    // servos do not waste battery energy on micro-adjustments under clouds.
    const bool lowPowerMode = telemetry.battery.isLow ||
                              (Config::ML::ENABLE_ML_POWER_POLICY &&
                               telemetry.ml.isValid &&
                               telemetry.ml.isPowerSaveCondition);
    float panCmd  = 0.0f;
    float tiltCmd = 0.0f;
    if (g_kinematics.compute(targetPan, targetTilt,
                             g_servoController.getCurrentPan(), g_servoController.getCurrentTilt(),
                             lowPowerMode, panCmd, tiltCmd)) {
        g_servoController.setTargetAngles(panCmd, tiltCmd);
    }
}
