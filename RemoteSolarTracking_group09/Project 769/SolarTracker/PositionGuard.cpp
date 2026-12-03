#include "PositionGuard.h"
#include "FlashStore.h"
#include "IMUModule.h"
#include "Kinematics.h"
#include "ServoController.h"
#include "Watchdog.h"
#include <math.h>

PositionGuard g_positionGuard;

PositionGuard::PositionGuard()
    : m_record{Config::Servos::PARK_PAN_DEG,
               Config::Servos::PARK_TILT_DEG,
               Config::Servos::PARK_TILT_DEG,
               false,
               0,
               false,
               0},
      m_sensorSnapshot{} {
  m_sensorSnapshot.valid = false;
}

void PositionGuard::recordPose(float panServoDeg, float tiltServoDeg,
                               const IMUAttitude &imu) {
  m_record.panServoDeg = panServoDeg;
  m_record.tiltServoDeg = tiltServoDeg;
  m_record.imuPitchDeg = imu.pitchDeg;
  m_record.imuWasValid = imu.isValid;
  m_record.timestampMs = millis();
  m_record.valid = true;
}

void PositionGuard::recordSensorData(const SystemTelemetry &telemetry) {
  m_sensorSnapshot.rawOptics = telemetry.optics;
  m_sensorSnapshot.rawThermal = telemetry.thermal;
  m_sensorSnapshot.rawPower = telemetry.power;
  m_sensorSnapshot.rawBattery = telemetry.battery;
  m_sensorSnapshot.rawSpectral = telemetry.spectral;
  m_sensorSnapshot.filtered = telemetry.filtered;
  m_sensorSnapshot.ml = telemetry.ml;
  m_sensorSnapshot.timestampMs = millis();
  m_sensorSnapshot.valid = true;
}

void PositionGuard::clear() { m_record.valid = false; }

HoldPlanner::CheckDecision PositionGuard::verify(const IMUAttitude &currentImu,
                                                 float targetPanDeg,
                                                 float targetTiltDeg,
                                                 float &outMeasuredPitch,
                                                 float &outExpectedPitch) {
  const float tol = Config::StepHold::CHECK_TILT_TOLERANCE_DEG;

  // Expected physical elevation for the recorded tilt servo angle
  // (With IMU_MOUNT_Y_DOWN_Z_FRONT = true, atan2(az, -ay) spans 0..180 deg directly)
  outExpectedPitch = (!Config::Homing::IMU_MOUNT_Y_DOWN_Z_FRONT && m_record.tiltServoDeg > 90.0f)
                         ? (180.0f - m_record.tiltServoDeg)
                         : m_record.tiltServoDeg;
  outMeasuredPitch = currentImu.pitchDeg;

  // 1. Check if recorded Pan or Tilt differs from current target
  if (!m_record.valid || fabsf(m_record.panServoDeg - targetPanDeg) > tol ||
      fabsf(m_record.tiltServoDeg - targetTiltDeg) > tol) {
    return HoldPlanner::CHECK_MOVE_TO_TARGET;
  }

  // 2. Delegate tilt/pitch comparison to HoldPlanner::evaluateCheck
  //    Also check relative drift against the baseline IMU reading recorded
  //    right before sleep so even an uncalibrated mounting offset still catches
  //    physical disturbances during sleep!
  HoldPlanner::CheckDecision decision = HoldPlanner::evaluateCheck(
      currentImu.pitchDeg, currentImu.isValid, m_record.tiltServoDeg,
      m_record.valid, targetTiltDeg, tol);

  if (decision == HoldPlanner::CHECK_OK && currentImu.isValid &&
      m_record.imuWasValid) {
    if (fabsf(currentImu.pitchDeg - m_record.imuPitchDeg) > tol) {
      decision = HoldPlanner::CHECK_REASSERT;
    }
  }

  if (decision == HoldPlanner::CHECK_REASSERT) {
    m_record.disturbanceCount++;
  }

  return decision;
}

// =============================================================================
// Phase 9b Step 5: Safe 2.5 deg Tilt Probe, Vertical Home (Y Down) & Compass Sweep
// =============================================================================
namespace {
    // Kasa algebraic least-squares circle fit on 2D points (x[i], z[i])
    // Solves: x^2 + z^2 = A*x + B*z + C -> cx = A/2, cz = B/2, R = sqrt(C + cx^2 + cz^2)
    bool fitCircle2D(const float *x, const float *z, uint8_t n,
                     float &outCx, float &outCz, float &outR, float &outRmsRatio) {
        if (n < 4) return false;

        double mx = 0.0, mz = 0.0;
        for (uint8_t i = 0; i < n; i++) {
            mx += x[i];
            mz += z[i];
        }
        mx /= (double)n;
        mz /= (double)n;

        double suu = 0.0, suv = 0.0, svv = 0.0, suuu = 0.0, svvv = 0.0, suvv = 0.0, svuu = 0.0;
        for (uint8_t i = 0; i < n; i++) {
            double u = (double)x[i] - mx;
            double v = (double)z[i] - mz;
            suu  += u * u;
            suv  += u * v;
            svv  += v * v;
            suuu += u * u * u;
            svvv += v * v * v;
            suvv += u * v * v;
            svuu += v * u * u;
        }

        const double det = suu * svv - suv * suv;
        if (fabs(det) < 1e-6) return false;

        const double rhs1 = 0.5 * (suuu + suvv);
        const double rhs2 = 0.5 * (svvv + svuu);
        const double uc = (rhs1 * svv - rhs2 * suv) / det;
        const double vc = (suu * rhs2 - suv * rhs1) / det;

        const double r2 = uc * uc + vc * vc + (suu + svv) / (double)n;
        if (r2 <= 1e-6) return false;

        outCx = (float)(mx + uc);
        outCz = (float)(mz + vc);
        outR  = (float)sqrt(r2);

        double sumSqErr = 0.0;
        for (uint8_t i = 0; i < n; i++) {
            double dx = (double)x[i] - (double)outCx;
            double dz = (double)z[i] - (double)outCz;
            double dr = sqrt(dx * dx + dz * dz) - (double)outR;
            sumSqErr += dr * dr;
        }
        const double rms = sqrt(sumSqErr / (double)n);
        outRmsRatio = (outR > 1e-3f) ? (float)(rms / (double)outR) : 1.0f;
        return true;
    }

    float wrap360(float deg) {
        float r = fmodf(deg, 360.0f);
        if (r < 0.0f) r += 360.0f;
        return r;
    }

    float wrapSigned180(float deg) {
        float r = fmodf(deg + 180.0f, 360.0f);
        if (r < 0.0f) r += 360.0f;
        return r - 180.0f;
    }
}

bool PositionGuard::runCommissioning(SystemTelemetry &telemetry) {
    Serial.println(F("\n[HOME] ===================================================="));
    Serial.println(F("[HOME] Phase 9b Step 5: Safe Startup Homing & Compass Sweep"));
    Serial.println(F("[HOME] Mount: +Y DOWN = Panel Vertical (0 deg), +Z Front"));
    Serial.println(F("[HOME] ===================================================="));

    telemetry.errorFlags &= ~(ErrorFlags::ERR_HOMING_ABORTED | ErrorFlags::ERR_COMPASS_UNRELIABLE);
    const bool prevPanInverted  = g_servoController.isPanInverted();
    const bool prevTiltInverted = g_servoController.isTiltInverted();
    const float rawStartPan  = prevPanInverted
                                   ? (Config::Servos::PAN_MAX_DEG - g_servoController.getCurrentPan())
                                   : g_servoController.getCurrentPan();
    const float rawStartTilt = prevTiltInverted
                                   ? (Config::Servos::TILT_MAX_DEG - g_servoController.getCurrentTilt())
                                   : g_servoController.getCurrentTilt();
    auto restoreInversionOnAbort = [&]() {
        const float curRawPan  = g_servoController.getCurrentPan();
        const float curRawTilt = g_servoController.getCurrentTilt();
        g_servoController.forceDetach();
        g_servoController.setInverted(prevPanInverted, prevTiltInverted);
        g_servoController.begin(Config::Pins::SERVO_PAN_PIN, Config::Pins::SERVO_TILT_PIN,
                                prevPanInverted  ? (Config::Servos::PAN_MAX_DEG  - curRawPan)  : curRawPan,
                                prevTiltInverted ? (Config::Servos::TILT_MAX_DEG - curRawTilt) : curRawTilt,
                                false);
    };
    g_servoController.forceDetach();
    g_servoController.setInverted(false, false); // Probe in raw uninverted hardware direction
    g_servoController.begin(Config::Pins::SERVO_PAN_PIN, Config::Pins::SERVO_TILT_PIN,
                            rawStartPan, rawStartTilt, false);
    g_watchdog.kick();

    // -------------------------------------------------------------------------
    // Stage 1: Rest gravity read + Gentle 2.5 deg Tilt Probe (Gear Safety!)
    // -------------------------------------------------------------------------
    float ax0 = 0.0f, ay0 = 0.0f, az0 = 0.0f, elev0 = 0.0f;
    if (!g_imuModule.readAveragedAccel(ax0, ay0, az0, elev0, 10)) {
        restoreInversionOnAbort();
        Serial.println(F("[HOME] ABORT: IMU accelerometer unavailable — cannot safely home tilt."));
        telemetry.errorFlags |= ErrorFlags::ERR_HOMING_ABORTED;
        return false;
    }

    const float startTiltServo = g_servoController.getCurrentTilt();
    const float probeDelta = (startTiltServo <= 170.0f)
                                 ? Config::Homing::TILT_PROBE_STEP_DEG
                                 : -Config::Homing::TILT_PROBE_STEP_DEG;

    Serial.print(F("[HOME] Stage 1: Rest elev = "));
    Serial.print(elev0, 2);
    Serial.print(F(" deg (ay=")); Serial.print(ay0, 2);
    Serial.print(F(", az=")); Serial.print(az0, 2);
    Serial.print(F("). Nudging Tilt by "));
    Serial.print(probeDelta, 1);
    Serial.println(F(" deg..."));

    g_servoController.moveTiltSingleBlocking(startTiltServo + probeDelta, Config::Homing::HOMING_SLEW_DEG_PER_SEC);
    delay(Config::Homing::TILT_PROBE_SETTLE_MS);
    g_watchdog.kick();

    float ax1 = 0.0f, ay1 = 0.0f, az1 = 0.0f, elev1 = 0.0f;
    if (!g_imuModule.readAveragedAccel(ax1, ay1, az1, elev1, 10)) {
        restoreInversionOnAbort();
        telemetry.errorFlags |= ErrorFlags::ERR_HOMING_ABORTED;
        Serial.println(F("[HOME] ABORT: IMU read failed after tilt probe."));
        return false;
    }

    const float deltaElev = elev1 - elev0;
    Serial.print(F("[HOME] Probe result: elev1 = "));
    Serial.print(elev1, 2);
    Serial.print(F(" deg (delta = "));
    Serial.print(deltaElev, 2);
    Serial.println(F(" deg)"));

    if (fabsf(deltaElev) < Config::Homing::TILT_PROBE_MIN_DELTA_DEG) {
        restoreInversionOnAbort();
        telemetry.errorFlags |= ErrorFlags::ERR_HOMING_ABORTED;
        Serial.println(F("[HOME] ABORT: 2.5 deg probe produced < 0.4 deg motion! Stopping to protect gears."));
        return false;
    }

    const int8_t tiltDirSign = (deltaElev * probeDelta > 0.0f) ? 1 : -1;
    Serial.print(F("[HOME] Tilt direction verified: sign = "));
    Serial.println(tiltDirSign > 0 ? F("+1 (normal)") : F("-1 (inverted)"));

    // -------------------------------------------------------------------------
    // Stage 2: Closed-Loop Incremental Step to Panel Vertical (0 deg, +Y Down)
    // -------------------------------------------------------------------------
    Serial.println(F("[HOME] Stage 2: Stepping Tilt gently to Vertical (0 deg, +Y down)..."));
    float curElev = elev1;
    float curServoTilt = g_servoController.getCurrentTilt();

    for (uint8_t iter = 0; iter < 40; iter++) {
        g_watchdog.kick();
        const float errDeg = Config::Homing::TILT_VERTICAL_TARGET_DEG - curElev;
        if (fabsf(errDeg) <= Config::Homing::TILT_VERTICAL_TOL_DEG) {
            Serial.print(F("[HOME] Panel Vertical reached! IMU elev = "));
            Serial.print(curElev, 2);
            Serial.print(F(" deg at Tilt servo = "));
            Serial.print(curServoTilt, 1);
            Serial.println(F(" deg"));
            break;
        }

        float stepPanelDeg = errDeg;
        if (stepPanelDeg > Config::Homing::TILT_HOME_STEP_DEG)  stepPanelDeg = Config::Homing::TILT_HOME_STEP_DEG;
        if (stepPanelDeg < -Config::Homing::TILT_HOME_STEP_DEG) stepPanelDeg = -Config::Homing::TILT_HOME_STEP_DEG;

        const float stepServoDeg = stepPanelDeg * (float)tiltDirSign;
        const float nextServoTilt = curServoTilt + stepServoDeg;
        if (nextServoTilt < Config::Servos::TILT_MIN_DEG || nextServoTilt > Config::Servos::TILT_MAX_DEG) {
            Serial.println(F("[HOME] Reached Tilt servo software limit while homing to vertical."));
            break;
        }

        g_servoController.moveTiltSingleBlocking(nextServoTilt, Config::Homing::HOMING_SLEW_DEG_PER_SEC);
        delay(300);
        g_watchdog.kick();

        float ax = 0.0f, ay = 0.0f, az = 0.0f, newElev = curElev;
        if (!g_imuModule.readAveragedAccel(ax, ay, az, newElev, 8)) {
            break;
        }

        // Stall / hard-stop protection on every incremental step
        if (fabsf(stepPanelDeg) >= 1.5f && fabsf(newElev - curElev) < 0.3f) {
            restoreInversionOnAbort();
            telemetry.errorFlags |= ErrorFlags::ERR_HOMING_ABORTED;
            Serial.println(F("[HOME] ABORT: Tilt stalled during vertical step — stopping to protect gears!"));
            return false;
        }

        curElev      = newElev;
        curServoTilt = g_servoController.getCurrentTilt();
    }

    const float logicalTiltDeg = (tiltDirSign < 0)
                                     ? (Config::Servos::TILT_MAX_DEG - curServoTilt)
                                     : curServoTilt;
    const float tiltOffsetDeg = curElev - logicalTiltDeg;
    g_servoController.forceDetach();

    // -------------------------------------------------------------------------
    // Stage 3: Compass Yaw Sweep (Panel Vertical, +Y Down -> Horizontal X-Z Plane)
    // -------------------------------------------------------------------------
    Serial.println(F("[HOME] Stage 3: Compass Yaw Sweep (servos detached during mag reads)..."));
    constexpr uint8_t MAX_SWEEP = 16;
    const uint8_t steps = (Config::Homing::YAW_SWEEP_STEPS <= MAX_SWEEP)
                              ? Config::Homing::YAW_SWEEP_STEPS : MAX_SWEEP;
    float sweepPanDeg[MAX_SWEEP];
    float magX[MAX_SWEEP];
    float magY[MAX_SWEEP];
    float magZ[MAX_SWEEP];
    uint8_t validSamples = 0;

    for (uint8_t i = 0; i < steps; i++) {
        g_watchdog.kick();
        const float frac = (steps > 1) ? ((float)i / (float)(steps - 1)) : 0.0f;
        const float targetPan = Config::Homing::YAW_SWEEP_MIN_DEG +
                                frac * (Config::Homing::YAW_SWEEP_MAX_DEG - Config::Homing::YAW_SWEEP_MIN_DEG);

        g_servoController.movePanSingleBlocking(targetPan, Config::Homing::HOMING_SLEW_DEG_PER_SEC);
        g_servoController.forceDetach(); // Zero motor current during magnetometer read!
        delay(Config::Homing::YAW_SWEEP_SETTLE_MS);
        g_watchdog.kick();

        float mx = 0.0f, my = 0.0f, mz = 0.0f;
        if (g_imuModule.readAveragedMag(mx, my, mz, Config::Homing::YAW_SWEEP_MAG_SAMPLES)) {
            sweepPanDeg[validSamples] = targetPan;
            magX[validSamples]        = mx;
            magY[validSamples]        = my;
            magZ[validSamples]        = mz;
            validSamples++;
        }
    }

    float cx = 0.0f, cz = 0.0f, radius = 0.0f, rmsRatio = 1.0f;
    float calibratedYawZero = Kinematics::isYaw180Mode()
                                  ? Config::Kin::YAW_180_SERVO0_PANEL_DEG
                                  : Config::Kin::YAW_SERVO0_PANEL_DEG;
    bool  compassValid      = false;
    bool  panInverted       = prevPanInverted;

    if (validSamples >= 5 && fitCircle2D(magX, magZ, validSamples, cx, cz, radius, rmsRatio)) {
        // Check vertical dip consistency across sweep
        float minMy = magY[0], maxMy = magY[0];
        for (uint8_t i = 1; i < validSamples; i++) {
            if (magY[i] < minMy) minMy = magY[i];
            if (magY[i] > maxMy) maxMy = magY[i];
        }
        const float dipSpreadDeg = atan2f((maxMy - minMy) * 0.5f, radius) * 57.2957795f;

        Serial.print(F("[HOME] Circle fit: cx=")); Serial.print(cx, 1);
        Serial.print(F(" uT, cz=")); Serial.print(cz, 1);
        Serial.print(F(" uT, R=")); Serial.print(radius, 1);
        Serial.print(F(" uT, rms=")); Serial.print(rmsRatio * 100.0f, 1);
        Serial.print(F("%, dipSpread=")); Serial.print(dipSpreadDeg, 1);
        Serial.println(F(" deg"));

        if (radius >= Config::Homing::MAG_MIN_RADIUS_UT &&
            radius <= Config::Homing::MAG_MAX_RADIUS_UT &&
            rmsRatio <= Config::Homing::MAG_MAX_RESIDUAL_RATIO &&
            dipSpreadDeg <= Config::Homing::MAG_MAX_DIP_SPREAD_DEG) {

            // Auto-detect whether raw Pan (20 -> 160 deg) rotates CW (+azimuth) or CCW (-azimuth)
            float trueYaws[MAX_SWEEP];
            float signedSweepDeg = 0.0f;
            for (uint8_t i = 0; i < validSamples; i++) {
                const float magAngleDeg = atan2f(magX[i] - cx, magZ[i] - cz) * 57.2957795f;
                trueYaws[i] = wrap360(-magAngleDeg + Config::Homing::MAG_DECLINATION_DEG);
                if (i > 0) {
                    signedSweepDeg += wrapSigned180(trueYaws[i] - trueYaws[i - 1]);
                }
            }
            if (fabsf(signedSweepDeg) > 25.0f) {
                panInverted = (signedSweepDeg < 0.0f);
                Serial.print(F("[HOME] Pan rotation sense detected: "));
                Serial.println(panInverted ? F("CCW -> enabling Pan inversion") : F("CW (normal)"));
            }

            // Estimate panel yaw when logical Pan servo = 0 deg using circular mean over all sweep points
            double sumSin = 0.0, sumCos = 0.0;
            for (uint8_t i = 0; i < validSamples; i++) {
                const float logicalPan  = panInverted
                                              ? (Config::Servos::PAN_MAX_DEG - sweepPanDeg[i])
                                              : sweepPanDeg[i];
                const float zEstRad     = wrap360(trueYaws[i] - logicalPan * Kinematics::activeYawGearRatio()) * 0.0174532925f;
                sumSin += sin((double)zEstRad);
                sumCos += cos((double)zEstRad);
            }
            calibratedYawZero = wrap360((float)(atan2(sumSin, sumCos) * 57.2957795));
            compassValid      = true;
            Kinematics::setYawServo0PanelDeg(calibratedYawZero);

            Serial.print(F("[HOME] Compass PASSED! Calibrated YAW_SERVO0_PANEL_DEG = "));
            Serial.print(calibratedYawZero, 1);
            Serial.println(F(" deg"));
        } else {
            telemetry.errorFlags |= ErrorFlags::ERR_COMPASS_UNRELIABLE;
            Serial.println(F("[HOME] Compass quality gate FAILED (indoor magnetic interference?) -> using assembly zero."));
        }
    } else {
        telemetry.errorFlags |= ErrorFlags::ERR_COMPASS_UNRELIABLE;
        Serial.println(F("[HOME] Compass sweep had insufficient/degenerate data -> using assembly zero."));
    }

    // -------------------------------------------------------------------------
    // Stage 4: Move to East / Vertical Home & Persist Calibration to FlashStore
    // -------------------------------------------------------------------------
    const float eastPanLogical = Kinematics::yawToServo(Config::Homing::HOME_EAST_PANEL_YAW_DEG);
    const float eastPanRaw     = panInverted
                                     ? (Config::Servos::PAN_MAX_DEG - eastPanLogical)
                                     : eastPanLogical;
    Serial.print(F("[HOME] Stage 4: Moving to East / Vertical Home (Pan="));
    Serial.print(eastPanLogical, 1);
    Serial.print(F(" deg, Tilt="));
    Serial.print(logicalTiltDeg, 1);
    Serial.println(F(" deg) and saving to Flash..."));

    g_servoController.movePanSingleBlocking(eastPanRaw, Config::Homing::HOMING_SLEW_DEG_PER_SEC);
    g_servoController.forceDetach();
    delay(Config::Homing::YAW_SWEEP_SETTLE_MS);
    g_watchdog.kick();

    float hmx = 0.0f, hmy = 0.0f, hmz = 0.0f;
    g_imuModule.readAveragedMag(hmx, hmy, hmz, 10);

    // Apply learned pan/tilt inversion & IMU pitch mounting offset immediately (without jumping detached servo)
    g_servoController.setInverted(panInverted, tiltDirSign < 0);
    g_servoController.begin(Config::Pins::SERVO_PAN_PIN, Config::Pins::SERVO_TILT_PIN,
                            eastPanLogical, logicalTiltDeg, false);
    g_imuModule.setPitchOffset(tiltOffsetDeg);

    FlashRecord rec = g_flashStore.record();
    rec.flags = FlashFlags::COMMISSIONED |
                (compassValid ? FlashFlags::COMPASS_VALID : 0) |
                ((tiltDirSign < 0) ? FlashFlags::TILT_INVERTED : 0) |
                (Kinematics::isYaw180Mode() ? FlashFlags::YAW_180_MODE : 0) |
                (panInverted ? FlashFlags::PAN_INVERTED : 0);
    rec.panServoDeg       = g_servoController.getCurrentPan();
    rec.tiltServoDeg      = logicalTiltDeg;
    rec.tiltDirSign       = tiltDirSign;
    rec.tiltOffsetDeg     = tiltOffsetDeg;
    rec.yawServo0PanelDeg = calibratedYawZero;
    rec.yawGearRatio      = Kinematics::activeYawGearRatio();
    rec.magHardIronX      = cx;
    rec.magHardIronZ      = cz;
    rec.homeMagX          = hmx;
    rec.homeMagY          = hmy;
    rec.homeMagZ          = hmz;

    if (g_flashStore.saveCalibration(rec)) {
        Serial.print(F("[HOME] Calibration & Home saved to Flash (seq="));
        Serial.print(g_flashStore.getWriteCount());
        Serial.println(F("). Homing complete!"));
    } else {
        Serial.println(F("[HOME] WARNING: FlashStore save failed."));
    }

    return true;
}
