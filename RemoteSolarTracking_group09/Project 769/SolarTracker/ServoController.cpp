/**
 * @file ServoController.cpp
 * @brief Dual-Axis MG90S Servo Controller with Slew-Rate Limiting & Battery Saving
 * 
 * HARDWARE & ELECTRICAL CONSIDERATIONS:
 * 1. Current Surge Mitigation:
 *    - Standard MG90S hobby servos draw 500mA - 800mA stall/acceleration current.
 *    - An abrupt change in angle (e.g. 0° to 90°) causes the motor to demand peak inrush
 *      current, which can collapse the 5V booster rail and cause the MCU to brownout.
 *    - Solution: We implement a smooth non-blocking slew-rate limiter. Instead of jumping
 *      to the target angle, the controller advances in micro-increments at 50 Hz, capped
 *      by MAX_SLEW_RATE_DEG_PER_SEC (25 deg/sec). This yields silent, vibration-free motion
 *      and keeps booster current draws low and steady.
 * 2. Idle Detachment (Battery Conservation):
 *    - When stationary, standard servos consume 10mA - 50mA of continuous holding current.
 *    - Since solar position changes very slowly (~0.004 deg/sec), the panel remains
 *      stationary for long periods.
 *    - Once the target angle is reached and held stationary for > 2.5s, the controller
 *      automatically calls detach() to turn off PWM pulses. The metal gears of the MG90S
 *      hold physical position mechanically, saving valuable energy from the 18650 battery!
 *    - As soon as a new tracking angle is commanded, the controller instantly re-attaches.
 */

#include "ServoController.h"
#include "FlashStore.h"
#include "Watchdog.h"
#include <math.h>

// Global servo controller singleton instance
ServoController g_servoController;

ServoController::ServoController()
    : m_panPin(Config::Pins::SERVO_PAN_PIN),
      m_tiltPin(Config::Pins::SERVO_TILT_PIN),
      m_initialized(false),
      m_attached(false),
      m_panAttached(false),
      m_tiltAttached(false),
      m_autoDetachEnabled(Config::Servos::AUTO_DETACH_ENABLED),
      m_autoDetachTimeoutMs(2500),
      m_stationaryStartMs(0),
      m_panInverted(false),
      m_tiltInverted(false),
      m_targetPanDeg(Config::Servos::PARK_PAN_DEG),
      m_targetTiltDeg(Config::Servos::PARK_TILT_DEG),
      m_currentPanDeg(Config::Servos::PARK_PAN_DEG),
      m_currentTiltDeg(Config::Servos::PARK_TILT_DEG),
      m_maxSpeedDegPerSec(Config::Servos::MAX_SLEW_RATE_DEG_PER_SEC),
      m_lastStepMs(0),
      m_yawPhaseStartMs(0),
      m_movePhase(PHASE_IDLE),
      m_isMoving(false),
      m_reassertPending(false) {
}

/**
 * @brief Helper utility to restrict a value within a specified [min, max] range
 */
float ServoController::clamp(float value, float minVal, float maxVal) {
    if (value < minVal) return minVal;
    if (value > maxVal) return maxVal;
    return value;
}

/**
 * @brief Initializes PWM signal pins and commands initial safe stow position
 * @param panPin PWM GPIO pin for Azimuth / Pan servo
 * @param tiltPin PWM GPIO pin for Elevation / Tilt servo
 * @return true if initialized
 */
bool ServoController::begin(uint8_t panPin, uint8_t tiltPin,
                            float initPanDeg, float initTiltDeg,
                            bool attachOnBoot) {
    m_panPin  = panPin;
    m_tiltPin = tiltPin;

    // Seed current & target to restored flash position (prevents reboot jump!)
    m_targetPanDeg   = clamp(initPanDeg,  Config::Servos::PAN_MIN_DEG,  Config::Servos::PAN_MAX_DEG);
    m_targetTiltDeg  = clamp(initTiltDeg, Config::Servos::TILT_MIN_DEG, Config::Servos::TILT_MAX_DEG);
    m_currentPanDeg  = m_targetPanDeg;
    m_currentTiltDeg = m_targetTiltDeg;

    if (attachOnBoot) {
        // Sequenced startup assertion: Servo 1 (Pan) first, then Servo 2 (Tilt)
        attachPanServo();
        writeRawPan(m_currentPanDeg);
        delay(60);
        detachPanServo();
        attachTiltServo();
        writeRawTilt(m_currentTiltDeg);
    } else {
        // Clamp both detached PWM lines LOW (0V) on boot to prevent floating noise pickup & backfeed
        pinMode(m_panPin, OUTPUT);
        digitalWrite(m_panPin, LOW);
        pinMode(m_tiltPin, OUTPUT);
        digitalWrite(m_tiltPin, LOW);
    }

    m_lastStepMs        = millis();
    m_stationaryStartMs = millis();
    m_yawPhaseStartMs   = 0;
    m_movePhase         = PHASE_IDLE;
    m_reassertPending   = false;
    m_initialized       = true;

    return true;
}

void ServoController::moveTiltSingleBlocking(float targetTiltDeg, float speedDegPerSec) {
    if (!m_initialized) return;
    targetTiltDeg = clamp(targetTiltDeg, Config::Servos::TILT_MIN_DEG, Config::Servos::TILT_MAX_DEG);
    if (speedDegPerSec < 1.0f) speedDegPerSec = 10.0f;

    detachPanServo();
    attachTiltServo();
    m_targetTiltDeg = targetTiltDeg;

    uint32_t lastMs = millis();
    while (fabsf(m_targetTiltDeg - m_currentTiltDeg) > 0.1f) {
        g_watchdog.kick();
        uint32_t now = millis();
        float dt = (float)(now - lastMs) / 1000.0f;
        if (dt < 0.01f) { delay(10); continue; }
        if (dt > 0.1f) dt = 0.05f;
        lastMs = now;

        float maxStep = speedDegPerSec * dt;
        float diff = m_targetTiltDeg - m_currentTiltDeg;
        if (fabsf(diff) <= maxStep) m_currentTiltDeg = m_targetTiltDeg;
        else m_currentTiltDeg += (diff > 0.0f) ? maxStep : -maxStep;

        writeRawTilt(m_currentTiltDeg);
        delay(15);
    }
    writeRawTilt(m_currentTiltDeg);
    m_lastStepMs = millis();
    m_stationaryStartMs = millis();
}

void ServoController::movePanSingleBlocking(float targetPanDeg, float speedDegPerSec) {
    if (!m_initialized) return;
    targetPanDeg = clamp(targetPanDeg, Config::Servos::PAN_MIN_DEG, Config::Servos::PAN_MAX_DEG);
    if (speedDegPerSec < 1.0f) speedDegPerSec = 10.0f;

    detachTiltServo();
    attachPanServo();
    m_targetPanDeg = targetPanDeg;

    uint32_t lastMs = millis();
    while (fabsf(m_targetPanDeg - m_currentPanDeg) > 0.1f) {
        g_watchdog.kick();
        uint32_t now = millis();
        float dt = (float)(now - lastMs) / 1000.0f;
        if (dt < 0.01f) { delay(10); continue; }
        if (dt > 0.1f) dt = 0.05f;
        lastMs = now;

        float maxStep = speedDegPerSec * dt;
        float diff = m_targetPanDeg - m_currentPanDeg;
        if (fabsf(diff) <= maxStep) m_currentPanDeg = m_targetPanDeg;
        else m_currentPanDeg += (diff > 0.0f) ? maxStep : -maxStep;

        writeRawPan(m_currentPanDeg);
        delay(15);
    }
    writeRawPan(m_currentPanDeg);
    m_lastStepMs = millis();
    m_stationaryStartMs = millis();
}

void ServoController::attachPanServo() {
    if (m_panAttached) return;
#if HAS_ARDUINO_SERVO
    m_panServo.attach(m_panPin, Config::Servos::PULSE_MIN_US, Config::Servos::PULSE_MAX_US);
#else
    pinMode(m_panPin, OUTPUT);
#endif
    m_panAttached = true;
    m_attached    = m_panAttached || m_tiltAttached;
}

void ServoController::attachTiltServo() {
    if (m_tiltAttached) return;
#if HAS_ARDUINO_SERVO
    m_tiltServo.attach(m_tiltPin, Config::Servos::PULSE_MIN_US, Config::Servos::PULSE_MAX_US);
#else
    pinMode(m_tiltPin, OUTPUT);
#endif
    m_tiltAttached = true;
    m_attached     = m_panAttached || m_tiltAttached;
}

void ServoController::detachPanServo() {
    if (!m_panAttached) return;
#if HAS_ARDUINO_SERVO
    m_panServo.detach();
#endif
    // Explicitly clamp detached signal pin LOW (0V) to eliminate backfeed & EMI noise pickup
    pinMode(m_panPin, OUTPUT);
    digitalWrite(m_panPin, LOW);
    m_panAttached = false;
    m_attached    = m_panAttached || m_tiltAttached;
}

void ServoController::detachTiltServo() {
    if (!m_tiltAttached) return;
#if HAS_ARDUINO_SERVO
    m_tiltServo.detach();
#endif
    // Explicitly clamp detached signal pin LOW (0V) to eliminate backfeed & EMI noise pickup
    pinMode(m_tiltPin, OUTPUT);
    digitalWrite(m_tiltPin, LOW);
    m_tiltAttached = false;
    m_attached     = m_panAttached || m_tiltAttached;
}

/**
 * @brief Connects PWM pulse generation to GPIO pins (544us to 2400us pulses)
 */
void ServoController::attachServos() {
    if (Config::Servos::SEQUENCED_MOVE_ENABLED) {
        // Under sequenced control, only attach the servo for the active phase
        if (m_movePhase == PHASE_YAW_FIRST) {
            detachTiltServo();
            attachPanServo();
        } else if (m_movePhase == PHASE_TILT_SECOND) {
            detachPanServo();
            attachTiltServo();
        } else {
            attachPanServo();
        }
        return;
    }
    attachPanServo();
    attachTiltServo();
}

/**
 * @brief Detaches PWM pulse generation to eliminate idle holding current (saves 18650 power)
 */
void ServoController::detachServos() {
    detachPanServo();
    detachTiltServo();
}

/**
 * @brief Configures idle auto-detachment parameters
 * @param enable If true, turns off PWM signals when stationary
 * @param timeoutMs Idle duration in ms before detaching (default: 2500 ms)
 */
void ServoController::setAutoDetach(bool enable, uint32_t timeoutMs) {
    m_autoDetachEnabled   = enable;
    m_autoDetachTimeoutMs = timeoutMs;
}

/**
 * @brief Configures mechanical direction inversion for pan and tilt axes
 * Useful for adapting to different physical bracket/gear orientations without modifying tracking math.
 */
void ServoController::setInverted(bool panInverted, bool tiltInverted) {
    m_panInverted  = panInverted;
    m_tiltInverted = tiltInverted;
}

void ServoController::setPanInvertedSmooth(bool panInverted) {
    if (panInverted != m_panInverted) {
        // Mirror current logical angle so the physical horn stays at its exact current pulse width
        // (zero instantaneous jump / zero BQ25185 surge); subsequent moves slew smoothly at 25 deg/s.
        m_panInverted   = panInverted;
        m_currentPanDeg = Config::Servos::PAN_MAX_DEG - m_currentPanDeg;
        m_targetPanDeg  = m_currentPanDeg;
    }
}

/**
 * @brief Sets new commanded target angles (safely clamped to physical endstops)
 * @param targetPanDeg Commanded Azimuth/Pan (0 to 180 deg)
 * @param targetTiltDeg Commanded Elevation/Tilt (0 to 180 deg)
 */
void ServoController::setTargetAngles(float targetPanDeg, float targetTiltDeg) {
    // 1. Clamp target angles within physical rotation endstops to prevent mechanical binding
    float clampedPan  = clamp(targetPanDeg, Config::Servos::PAN_MIN_DEG, Config::Servos::PAN_MAX_DEG);
    float clampedTilt = clamp(targetTiltDeg, Config::Servos::TILT_MIN_DEG, Config::Servos::TILT_MAX_DEG);

    const bool panNeedsMove  = fabs(clampedPan  - m_currentPanDeg)  > Config::Tracking::SERVO_DEADBAND_DEG;
    const bool tiltNeedsMove = fabs(clampedTilt - m_currentTiltDeg) > Config::Tracking::SERVO_DEADBAND_DEG;

    m_targetPanDeg  = clampedPan;
    m_targetTiltDeg = clampedTilt;

    // 2. Deadband check: if commanded change exceeds threshold, wake up servos in sequence
    if (panNeedsMove || tiltNeedsMove) {
        const uint32_t now = millis();
        m_stationaryStartMs = 0;      // Reset idle timer
        m_lastStepMs        = now;    // Refresh step timestamp to ensure clean dt on first step

        if (Config::Servos::SEQUENCED_MOVE_ENABLED) {
            if (panNeedsMove) {
                if (m_movePhase != PHASE_YAW_FIRST) {
                    m_movePhase       = PHASE_YAW_FIRST;
                    m_yawPhaseStartMs = now;
                }
                detachTiltServo();
                attachPanServo();
            } else if (m_movePhase == PHASE_IDLE) {
                m_movePhase = PHASE_TILT_SECOND;
                detachPanServo();
                attachTiltServo();
            }
        } else {
            attachServos();
        }
    }
}

/**
 * @brief Commands panel to return to safe stow position
 */
void ServoController::park() {
    m_lastStepMs = millis();
    setTargetAngles(Config::Servos::PARK_PAN_DEG, Config::Servos::PARK_TILT_DEG);
}

/**
 * @brief Detaches both PWM outputs right away (used before MCU sleep)
 */
void ServoController::forceDetach() {
    detachServos();
    m_movePhase       = PHASE_IDLE;
    m_reassertPending = false;
    m_isMoving        = false;
}

/**
 * @brief Re-attaches the servos and re-drives the target angles in strict sequence:
 *        Servo 1 (Yaw/Pan) first, then Servo 2 (Tilt) second.
 */
void ServoController::reassert() {
    const uint32_t now = millis();
    m_lastStepMs        = now;
    m_stationaryStartMs = 0;
    m_yawPhaseStartMs   = now;
    m_movePhase         = PHASE_YAW_FIRST;
    m_reassertPending   = true;
    m_isMoving          = true;

    // Phase 1: attach only Servo 1 (Yaw) and drive it; Servo 2 (Tilt) waits for Phase 2
    detachTiltServo();
    attachPanServo();
    writeRawPan(m_currentPanDeg);
}

void ServoController::writeRawPan(float panDeg) {
    float outPan = m_panInverted ? (Config::Servos::PAN_MAX_DEG - panDeg) : panDeg;
#if HAS_ARDUINO_SERVO
    if (m_panAttached) {
        m_panServo.write((int)roundf(outPan));
    }
#endif
}

void ServoController::writeRawTilt(float tiltDeg) {
    float outTilt = m_tiltInverted ? (Config::Servos::TILT_MAX_DEG - tiltDeg) : tiltDeg;
#if HAS_ARDUINO_SERVO
    if (m_tiltAttached) {
        m_tiltServo.write((int)roundf(outTilt));
    }
#endif
}

/**
 * @brief Writes raw physical angle to hardware servos, taking inversion into account
 */
void ServoController::writeRawServos(float panDeg, float tiltDeg) {
    writeRawPan(panDeg);
    writeRawTilt(tiltDeg);
}

/**
 * @brief Main periodic motion interpolation loop (Called at 50 Hz from scheduler)
 * Smoothly advances current angles towards target angles, applying rate limiting and
 * Phase 9b two-phase sequencing (Servo 1 Yaw completes before Servo 2 Tilt starts).
 */
void ServoController::update(ServoState &outState) {
    if (!m_initialized) {
        outState.isMoving   = false;
        outState.isAttached = false;
        return;
    }

    // Compute elapsed time (dt) since last step in seconds
    uint32_t now = millis();
    if (m_lastStepMs == 0) {
        m_lastStepMs = now;
    }
    float dt = (float)(now - m_lastStepMs) / 1000.0f;
    m_lastStepMs = now;

    // Sanity-check dt against abnormal interruptions
    if (dt <= 0.0f || dt > 0.2f) dt = 0.02f;

    // Slew-Rate Limiter: Maximum degrees permitted to move during this step:
    // maxDelta = velocity_limit (deg/sec) * dt (sec)
    float maxDelta = m_maxSpeedDegPerSec * dt;

    if (Config::Servos::SEQUENCED_MOVE_ENABLED) {
        const float diffPan  = m_targetPanDeg  - m_currentPanDeg;
        const float diffTilt = m_targetTiltDeg - m_currentTiltDeg;
        const bool  panPending  = fabs(diffPan)  > 0.1f;
        const bool  tiltPending = fabs(diffTilt) > 0.1f;

        // Determine active phase if idle when work arrives
        if (m_movePhase == PHASE_IDLE) {
            if (panPending) {
                m_movePhase       = PHASE_YAW_FIRST;
                m_yawPhaseStartMs = now;
            } else if (tiltPending) {
                m_movePhase = PHASE_TILT_SECOND;
            }
        }

        if (m_movePhase == PHASE_YAW_FIRST) {
            // --- PHASE 1: Servo 1 (Yaw/Pan) moves first; Servo 2 (Tilt) stays detached ---
            detachTiltServo();
            attachPanServo();

            if (fabs(diffPan) <= maxDelta) {
                m_currentPanDeg = m_targetPanDeg;
            } else {
                m_currentPanDeg += (diffPan > 0.0f) ? maxDelta : -maxDelta;
            }
            writeRawPan(m_currentPanDeg);

            const bool panDone      = fabs(m_targetPanDeg - m_currentPanDeg) <= 0.1f;
            const bool yawTimedOut  = (now - m_yawPhaseStartMs) >= Config::Servos::YAW_PHASE_TIMEOUT_MS;
            const bool holdSettled  = !m_reassertPending || (now - m_yawPhaseStartMs >= 250);

            if ((panDone && holdSettled) || yawTimedOut) {
                if (tiltPending || m_reassertPending) {
                    // Hand off to Servo 2 (Tilt)
                    detachPanServo();
                    attachTiltServo();
                    writeRawTilt(m_currentTiltDeg);
                    m_movePhase       = PHASE_TILT_SECOND;
                    m_yawPhaseStartMs = now; // Re-use timestamp to time reassert hold on tilt
                } else {
                    m_movePhase       = PHASE_IDLE;
                    m_reassertPending = false;
                    if (Config::Servos::HOLD_BOTH_AFTER_MOVE) {
                        attachTiltServo();
                        writeRawTilt(m_currentTiltDeg);
                    }
                }
            }
        } else if (m_movePhase == PHASE_TILT_SECOND) {
            // --- PHASE 2: Servo 2 (Tilt) moves after Servo 1 (Yaw) has completed ---
            detachPanServo();
            attachTiltServo();

            if (fabs(diffTilt) <= maxDelta) {
                m_currentTiltDeg = m_targetTiltDeg;
            } else {
                m_currentTiltDeg += (diffTilt > 0.0f) ? maxDelta : -maxDelta;
            }
            writeRawTilt(m_currentTiltDeg);

            const bool tiltDone    = fabs(m_targetTiltDeg - m_currentTiltDeg) <= 0.1f;
            const bool holdSettled = !m_reassertPending || (now - m_yawPhaseStartMs >= 250);

            if (tiltDone && holdSettled) {
                m_reassertPending = false;
                // Check if Pan target shifted while Tilt was moving
                if (fabs(m_targetPanDeg - m_currentPanDeg) > 0.1f) {
                    detachTiltServo();
                    attachPanServo();
                    m_movePhase       = PHASE_YAW_FIRST;
                    m_yawPhaseStartMs = now;
                } else {
                    m_movePhase = PHASE_IDLE;
                    if (Config::Servos::HOLD_BOTH_AFTER_MOVE) {
                        // Both moves finished & stationary: re-attach Pan so both axes hold panel weight
                        attachPanServo();
                        writeRawPan(m_currentPanDeg);
                    }
                }
            }
        }

        const bool wasMoving = m_isMoving;
        m_isMoving = (m_movePhase != PHASE_IDLE) ||
                     (fabs(m_targetPanDeg  - m_currentPanDeg)  > 0.1f) ||
                     (fabs(m_targetTiltDeg - m_currentTiltDeg) > 0.1f);

        if (wasMoving && !m_isMoving) {
            // Phase 9b Step 4: persist settled servo position to rotating flash slot
            g_flashStore.savePose(m_currentPanDeg, m_currentTiltDeg);
        }

        if (m_isMoving) {
            m_stationaryStartMs = now;
        } else if (m_autoDetachEnabled && m_attached) {
            if (m_stationaryStartMs == 0) {
                m_stationaryStartMs = now;
            } else if ((uint32_t)(now - m_stationaryStartMs) >= m_autoDetachTimeoutMs) {
                detachServos(); // Disconnect PWM to drop holding current to 0mA
            }
        }
    } else {
        // Legacy simultaneous mode (when SEQUENCED_MOVE_ENABLED == false)
        float diffPan = m_targetPanDeg - m_currentPanDeg;
        if (fabs(diffPan) <= maxDelta) {
            m_currentPanDeg = m_targetPanDeg;
        } else {
            m_currentPanDeg += (diffPan > 0.0f) ? maxDelta : -maxDelta;
        }

        float diffTilt = m_targetTiltDeg - m_currentTiltDeg;
        if (fabs(diffTilt) <= maxDelta) {
            m_currentTiltDeg = m_targetTiltDeg;
        } else {
            m_currentTiltDeg += (diffTilt > 0.0f) ? maxDelta : -maxDelta;
        }

        bool moving = (fabs(m_targetPanDeg - m_currentPanDeg) > 0.1f) ||
                      (fabs(m_targetTiltDeg - m_currentTiltDeg) > 0.1f);
        m_isMoving = moving;

        if (m_isMoving) {
            attachServos();
            writeRawServos(m_currentPanDeg, m_currentTiltDeg);
            m_stationaryStartMs = now;
        } else if (m_autoDetachEnabled && m_attached) {
            if (m_stationaryStartMs == 0) {
                m_stationaryStartMs = now;
            } else if ((uint32_t)(now - m_stationaryStartMs) >= m_autoDetachTimeoutMs) {
                detachServos();
            }
        }
    }

    // Populate telemetry state structure
    outState.panTargetDeg   = m_targetPanDeg;
    outState.tiltTargetDeg  = m_targetTiltDeg;
    outState.panCurrentDeg  = m_currentPanDeg;
    outState.tiltCurrentDeg = m_currentTiltDeg;
    outState.isMoving       = m_isMoving;
    outState.isAttached     = m_attached;
}
