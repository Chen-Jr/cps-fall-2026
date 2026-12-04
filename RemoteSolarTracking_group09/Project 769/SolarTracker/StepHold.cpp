#include "StepHold.h"
#include "HoldPlanner.h"
#include "PositionGuard.h"
#include "RTCModule.h"
#include "ServoController.h"
#include "TrackingController.h"
#include "PowerModule.h"
#include "SpectralModule.h"
#include "IMUModule.h"
#include "LightModule.h"
#include "BLEComm.h"
#include "Watchdog.h"

StepHold g_stepHold;

StepHold::StepHold()
    : m_enabled(false),
      m_state(SH_DISABLED),
      m_stateSinceMs(0),
      m_hasPlan(false),
      m_park(false),
      m_planFailed(false),
      m_targetAzDeg(180.0f),
      m_targetElDeg(0.0f),
      m_holdSec(0),
      m_deadlineMs(0),
      m_wakeDeadlineMs(0),
      m_sleepStartMs(0),
      m_wakeTime{0, 0, 0, 0, 0, 0, false},
      m_nextWakeKind(HoldPlanner::WAKE_PLAN),
      m_fromCheckCorrection(false),
      m_planWasOverheating(false),
      m_planWasLowBatt(false),
      m_planWasCritical(false),
      m_planWasPowerSaveML(false),
      m_awakeSinceMs(0),
      m_lastConnectedMs(0),
      m_verifyRetries(0) {
}

void StepHold::begin() {
    m_enabled = Config::Features::ENABLE_STEP_HOLD;
    m_state   = SH_DISABLED;
    if (Config::Pins::SERVO_POWER_EN_PIN != 255) {
        pinMode(Config::Pins::SERVO_POWER_EN_PIN, OUTPUT);
        digitalWrite(Config::Pins::SERVO_POWER_EN_PIN, HIGH); // Rail on until step-hold takes over
    }
}

void StepHold::changeState(State s) {
    m_state        = s;
    m_stateSinceMs = millis();
}

bool StepHold::holdElapsed() const {
    return (int32_t)(millis() - m_deadlineMs) >= 0;
}

bool StepHold::wakeDeadlineElapsed() const {
    return (int32_t)(millis() - m_wakeDeadlineMs) >= 0;
}

void StepHold::powerServoRail(bool on) {
    if (Config::Pins::SERVO_POWER_EN_PIN == 255) return; // No power gate fitted
    digitalWrite(Config::Pins::SERVO_POWER_EN_PIN, on ? HIGH : LOW);
    if (on) delay(Config::StepHold::SERVO_POWER_STARTUP_MS);
}

void StepHold::setEnabled(bool enable) {
    if (enable == m_enabled) return;
    m_enabled = enable;
    if (!enable) {
        exitStepHold();
    } else {
        m_hasPlan             = false;
        m_park                = false;
        m_fromCheckCorrection = false;
        changeState(SH_WAKE_SETTLE);
    }
}

/**
 * @brief Leave step-and-hold: wake peripherals and hand control back to continuous tracking
 */
void StepHold::exitStepHold() {
    if (m_state == SH_SLEEPING) {
        wakeUp(HoldPlanner::WAKE_PLAN);
    }
    powerServoRail(true);
    g_bleComm.setActive(true);
    g_positionGuard.clear();
    m_hasPlan             = false;
    m_park                = false;
    m_fromCheckCorrection = false;
    m_state               = SH_DISABLED;
}

// -----------------------------------------------------------------------------
// Planning
// -----------------------------------------------------------------------------
void StepHold::doPlan(SystemTelemetry &t) {
    SystemDateTime now;
    if (!g_rtcModule.readDateTime(now) || !now.isValid) {
        // No usable time: cannot plan. Stay awake and retry shortly.
        m_planFailed     = true;
        m_hasPlan        = false;
        m_park           = false;
        m_deadlineMs     = millis() + 10000;
        m_wakeDeadlineMs = m_deadlineMs;
        m_awakeSinceMs   = millis();
        changeState(SH_AWAKE);
        return;
    }
    t.dateTime = now;
    m_planFailed = false;

    const bool lowBatt     = t.battery.isValid && t.battery.isLow;
    const bool critical    = t.battery.isValid && t.battery.isCritical;
    const bool mlPowerSave = Config::ML::ENABLE_ML_POWER_POLICY &&
                             t.ml.isValid && t.ml.isPowerSaveCondition;
    const bool useLowPowerHold = lowBatt || mlPowerSave;
    const bool overheating = g_trackingController.isThermalDerateEnabled() &&
                             t.thermal.isValid && t.thermal.isOverheating;
    const float floorEff   = useLowPowerHold ? Config::StepHold::FLOOR_EFFICIENCY_LOWBATT
                                             : Config::StepHold::FLOOR_EFFICIENCY;

    float derate = overheating ? Config::Tracking::TEMP_DERATE_TILT_OFFSET : 0.0f;

    const HoldPlan p = HoldPlanner::plan(now, floorEff, derate,
                                         useLowPowerHold ? Config::StepHold::MAX_HOLD_SEC_LOWBATT
                                                         : Config::StepHold::MAX_HOLD_SEC);
    if (!p.valid) {
        m_planFailed     = true;
        m_hasPlan        = false;
        m_deadlineMs     = millis() + 10000;
        m_wakeDeadlineMs = m_deadlineMs;
        m_awakeSinceMs   = millis();
        changeState(SH_AWAKE);
        return;
    }

    if (critical) {
        // Critical battery: stow and sleep long; the battery is re-checked on every wake
        m_park    = true;
        m_hasPlan = false;
        m_holdSec = Config::StepHold::CRITICAL_SLEEP_SEC;
    } else if (p.isNight) {
        m_park    = true;
        m_hasPlan = false;
        m_holdSec = p.holdSec;
    } else {
        m_park        = false;
        m_hasPlan     = true;
        m_targetAzDeg = p.targetAzDeg;
        m_targetElDeg = p.targetElDeg;
        m_holdSec     = p.holdSec;
    }

    // Snapshot environment flags for 15-min check early-replan detection
    m_planWasOverheating  = overheating;
    m_planWasLowBatt      = lowBatt;
    m_planWasCritical     = critical;
    m_planWasPowerSaveML  = mlPowerSave;
    m_fromCheckCorrection = false;

    m_deadlineMs    = millis() + m_holdSec * 1000UL;
    m_verifyRetries = 0;

    Serial.print(F("[STEPHOLD] "));
    if (m_park) {
        Serial.print(critical ? F("critical battery, parked") : F("night, parked"));
    } else {
        Serial.print(F("target az/el "));
        Serial.print(m_targetAzDeg, 1); Serial.print('/'); Serial.print(m_targetElDeg, 1);
        Serial.print(F(" half-sweep "));
        Serial.print(p.halfSweepDeg, 1);
        if (derate > 0.0f) { Serial.print(F(" derate ")); Serial.print(p.derateDeg, 1); }
    }
    Serial.print(F(", hold "));
    Serial.print(m_holdSec / 60); Serial.println(F(" min (15-min check active)"));

    powerServoRail(true);
    changeState(SH_MOVING);
}

// -----------------------------------------------------------------------------
// Phase 9b: 15-Minute Position & Environment Assurance Check
// -----------------------------------------------------------------------------
void StepHold::doCheckWake(SystemTelemetry &t) {
    // Wait WAKE_SETTLE_MS so IMU (fast-seeded from accel), Temp, and Battery tasks refresh
    if (millis() - m_stateSinceMs < Config::StepHold::WAKE_SETTLE_MS) {
        return;
    }

    // If the full hold deadline has already arrived, run a full plan instead
    if (holdElapsed()) {
        g_bleComm.setActive(true);
        changeState(SH_PLAN);
        return;
    }

    // 1. Check if thermal derate, battery tier, or ML weather state (Overcast <-> Sun) changed -> early re-plan
    const bool nowOverheating = g_trackingController.isThermalDerateEnabled() &&
                                t.thermal.isValid && t.thermal.isOverheating;
    const bool nowLowBatt     = t.battery.isValid && t.battery.isLow;
    const bool nowCritical    = t.battery.isValid && t.battery.isCritical;
    const bool nowPowerSaveML = Config::ML::ENABLE_ML_POWER_POLICY &&
                                t.ml.isValid && t.ml.isPowerSaveCondition;

    if (HoldPlanner::needsReplan(m_planWasOverheating, nowOverheating,
                                 m_planWasLowBatt,     nowLowBatt,
                                 m_planWasCritical,    nowCritical) ||
        (m_planWasPowerSaveML != nowPowerSaveML)) {
        Serial.println(F("[STEPHOLD] 15-min check: thermal/battery/ML weather state changed -> replanning"));
        g_bleComm.setActive(true);
        changeState(SH_PLAN);
        return;
    }

    // 2. Compare current IMU tilt, last recorded pose before sleep, and current target
    float measuredPitch = 0.0f;
    float expectedPitch = 0.0f;
    const HoldPlanner::CheckDecision decision = g_positionGuard.verify(
        t.imu,
        g_servoController.getTargetPan(),
        g_servoController.getTargetTilt(),
        measuredPitch,
        expectedPitch);

    if (decision == HoldPlanner::CHECK_OK) {
        t.errorFlags &= ~ErrorFlags::ERR_POSITION_DRIFT;
        Serial.print(F("[STEPHOLD] 15-min check OK (IMU pitch="));
        Serial.print(measuredPitch, 1);
        Serial.print(F(" deg, recorded tilt="));
        Serial.print(g_positionGuard.getRecord().tiltServoDeg, 1);
        Serial.println(F(" deg) -> back to sleep"));

        if (!tryEnterSleep(t)) {
            // USB serial or BLE kept us awake: transition to SH_AWAKE
            g_bleComm.setActive(true);
            m_awakeSinceMs    = millis();
            m_lastConnectedMs = millis();
            changeState(SH_AWAKE);
        }
        return;
    }

    // 3. Discrepancy detected (> tolerance): log, flag drift, and re-assert (Yaw first, Tilt second)
    t.errorFlags |= ErrorFlags::ERR_POSITION_DRIFT;
    Serial.print(F("[STEPHOLD] 15-min check CORRECTION needed (measured="));
    Serial.print(measuredPitch, 1);
    Serial.print(F(" deg, expected="));
    Serial.print(expectedPitch, 1);
    Serial.print(F(" deg, target tilt="));
    Serial.print(g_servoController.getTargetTilt(), 1);
    Serial.println(F(" deg) -> re-asserting Servo 1 (Yaw) then Servo 2 (Tilt)"));

    m_fromCheckCorrection = true;
    m_verifyRetries       = 0;
    powerServoRail(true);
    g_servoController.reassert();
    changeState(SH_MOVING);
}

// -----------------------------------------------------------------------------
// State machine
// -----------------------------------------------------------------------------
void StepHold::update(SystemTelemetry &t) {
    if (!m_enabled) return;

    const uint32_t now = millis();

    switch (m_state) {
        case SH_DISABLED:
            changeState(SH_WAKE_SETTLE);
            break;

        case SH_WAKE_SETTLE:
            if (now - m_stateSinceMs >= Config::StepHold::WAKE_SETTLE_MS) {
                changeState(SH_PLAN);
            }
            break;

        case SH_PLAN:
            doPlan(t);
            break;

        case SH_MOVING:
            // Give TrackingController / ServoController a moment to issue the command, then wait for move to end
            if (now - m_stateSinceMs > 600 && !t.servo.isMoving) {
                changeState(SH_SETTLE);
            } else if (now - m_stateSinceMs > Config::StepHold::MOVE_TIMEOUT_MS) {
                Serial.println(F("[STEPHOLD] WARNING: move timeout"));
                changeState(SH_SETTLE);
            }
            break;

        case SH_SETTLE:
            if (now - m_stateSinceMs < Config::StepHold::POST_MOVE_SETTLE_MS) break;

            if (Config::StepHold::IMU_VERIFY_ENABLED && !m_park &&
                (t.errorFlags & ErrorFlags::ERR_IMU_PITCH_MISMATCH)) {
                if (m_verifyRetries < Config::StepHold::IMU_VERIFY_RETRIES) {
                    // Retry once: re-command the same target
                    m_verifyRetries++;
                    Serial.println(F("[STEPHOLD] IMU mismatch after move, retrying"));
                    g_servoController.reassert();
                    changeState(SH_MOVING);
                    break;
                }
                // Still wrong: stop, flag the error and park until the next wake
                Serial.println(F("[STEPHOLD] IMU mismatch persists, parking"));
                m_hasPlan = false;
                m_park    = true;
                changeState(SH_MOVING);
                break;
            }

            // Record the settled pose and both raw + filtered sensor data in RAM before entering AWAKE / SLEEPING
            g_positionGuard.recordPose(
                g_servoController.getCurrentPan(),
                g_servoController.getCurrentTilt(),
                t.imu);
            g_positionGuard.recordSensorData(t);

            // If this move was a mid-sleep 15-min check correction, go straight back to sleep
            if (m_fromCheckCorrection) {
                m_fromCheckCorrection = false;
                if (tryEnterSleep(t)) {
                    break;
                }
                g_bleComm.setActive(true);
            }

            m_awakeSinceMs    = now;
            m_lastConnectedMs = now;
            changeState(SH_AWAKE);
            break;

        case SH_AWAKE:
            if (g_bleComm.isConnected()) {
                m_lastConnectedMs = now;       // Pi is talking to us: keep everything up
            }

            // Retry planning when there was no usable time
            if (m_planFailed) {
                if (holdElapsed()) changeState(SH_PLAN);
                break;
            }

            // Hold already over while we were kept awake (USB / BLE): plan the next step
            if (holdElapsed()) {
                changeState(SH_PLAN);
                break;
            }

            // BLE window is open for BLE_WINDOW_MS after the move, longer while a Pi is connected
            if (now - m_awakeSinceMs >= Config::StepHold::BLE_WINDOW_MS &&
                now - m_lastConnectedMs >= Config::StepHold::BLE_CONNECTED_IDLE_MS) {
                tryEnterSleep(t);
            }
            break;

        case SH_SLEEPING:
            // Handled by sleepSlice() from loop()
            break;

        case SH_CHECK_WAKE:
            doCheckWake(t);
            break;
    }
}

// -----------------------------------------------------------------------------
// Sleep / wake
// -----------------------------------------------------------------------------
bool StepHold::tryEnterSleep(const SystemTelemetry &t) {
    // Bench convenience: a USB terminal is open, so stay awake (hold still ends via holdElapsed)
    if (Config::StepHold::STAY_AWAKE_WHILE_USB && Serial) {
        return false;
    }
    if (g_bleComm.isConnected()) {
        return false;
    }

    const uint32_t nowMs = millis();
    if ((int32_t)(m_deadlineMs - nowMs) <= 1000) {
        return false; // Plan deadline is imminent
    }

    // Store latest raw + filtered sensor values right before sleep so they never reset to 0
    g_positionGuard.recordSensorData(t);

    // Compute the next wake (either a 15-min WAKE_CHECK or the final WAKE_PLAN)
    const uint32_t remainingSec = (uint32_t)((m_deadlineMs - nowMs) / 1000UL);
    const HoldPlanner::NextWake nw = HoldPlanner::nextWake(remainingSec, m_park);
    m_nextWakeKind   = nw.kind;
    m_wakeDeadlineMs = nowMs + nw.sleepSec * 1000UL;

    // 1. Servos: detach PWM and (if fitted) cut the servo rail
    g_servoController.forceDetach();
    powerServoRail(false);

    // 2. Sensors and radio down
    g_powerModule.sleep();      // INA260 shutdown
    g_spectralModule.sleep();   // AS7343 power off
    g_imuModule.sleep();        // BMI270/LSM9DS1 power down
    g_lightModule.sleep();      // APDS9960 power down
    g_bleComm.setActive(false); // BLE advertising off

    // 3. Wake source: DS3231 alarm (INT/SQW is open-drain, active LOW)
    if (g_rtcModule.hasAlarm()) {
        SystemDateTime rtcNow;
        if (g_rtcModule.readDateTime(rtcNow) && rtcNow.isValid) {
            m_wakeTime = HoldPlanner::addSeconds(rtcNow, nw.sleepSec);
            pinMode(Config::Pins::RTC_ALARM_PIN, INPUT_PULLUP);
            g_rtcModule.setAlarm(m_wakeTime);
        }
    }

    m_sleepStartMs = millis();
    changeState(SH_SLEEPING);
    return true;
}

void StepHold::wakeUp(HoldPlanner::WakeKind kind) {
    g_powerModule.wake();
    g_spectralModule.wake();
    g_imuModule.wake();
    g_lightModule.wake();
    if (g_rtcModule.hasAlarm()) {
        g_rtcModule.clearAlarm();
    }

    if (kind == HoldPlanner::WAKE_CHECK && !holdElapsed()) {
        // 15-min check wake: keep BLE off for minimal power unless we need to replan
        changeState(SH_CHECK_WAKE);
    } else {
        g_bleComm.setActive(true);
        changeState(SH_WAKE_SETTLE);
    }
}

/**
 * @brief One short sleep slice. mbed's delay() puts the CPU into its idle/sleep mode, so the
 * core sleeps between the 1 s watchdog kicks. Measure the real current on the bench (Phase 10):
 * USB, BLE or other peripherals may keep the SoC out of deep sleep.
 */
void StepHold::sleepSlice() {
    g_watchdog.kick();

    const uint32_t now = millis();

    bool alarmFired = false;
    if (g_rtcModule.hasAlarm() && digitalRead(Config::Pins::RTC_ALARM_PIN) == LOW) {
        // A stuck / shorted alarm pin must not cause an endless wake loop
        alarmFired = (now - m_sleepStartMs) >= Config::StepHold::ALARM_MIN_SLEEP_MS;
    }

    if (alarmFired || wakeDeadlineElapsed() || holdElapsed()) {
        const HoldPlanner::WakeKind kind = holdElapsed() ? HoldPlanner::WAKE_PLAN : m_nextWakeKind;
        wakeUp(kind);
        return;
    }

    uint32_t remaining = m_wakeDeadlineMs - now;
    uint32_t slice = remaining < Config::StepHold::WDT_SLEEP_SLICE_MS
                         ? remaining : Config::StepHold::WDT_SLEEP_SLICE_MS;
    if (slice == 0) slice = 1;
    delay(slice);
}
