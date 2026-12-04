#pragma once

#include <Arduino.h>
#include "Config.h"
#include "Types.h"

// Direct include so Arduino IDE / arduino-cli dependency discovery always finds Servo.h
#include <Servo.h>
#define HAS_ARDUINO_SERVO 1

/**
 * @brief Dual-Axis MG90S Servo Controller with Slew-Rate Limiting & Power Management
 * Provides smooth, non-blocking motion interpolation to prevent stall current surges
 * on the 5V booster rail, with software endstop clamping and idle detachment.
 */
class ServoController {
public:
    /**
     * @brief Sequenced two-phase motion state (Phase 9b):
     *   PHASE_IDLE        : Both servos stationary at target
     *   PHASE_YAW_FIRST   : Servo 1 (Pan / Yaw) actively moving; Servo 2 (Tilt) waits detached
     *   PHASE_TILT_SECOND : Servo 1 has finished; Servo 2 (Tilt) actively moving
     */
    enum MovePhase : uint8_t {
        PHASE_IDLE = 0,
        PHASE_YAW_FIRST,
        PHASE_TILT_SECOND
    };

    ServoController();

    /**
     * @brief Initialize servo PWM pins and establish starting position (restored from FlashStore in Step 4)
     * @param panPin       PWM pin for azimuth/pan servo (default from Config)
     * @param tiltPin      PWM pin for elevation/tilt servo (default from Config)
     * @param initPanDeg   Initial pan angle (restored from flash to prevent reboot jump)
     * @param initTiltDeg  Initial tilt angle (restored from flash to prevent reboot jump)
     * @param attachOnBoot If false, leaves servos detached until first commanded move or safe homing probe
     * @return true if initialized successfully
     */
    bool begin(uint8_t panPin = Config::Pins::SERVO_PAN_PIN,
               uint8_t tiltPin = Config::Pins::SERVO_TILT_PIN,
               float initPanDeg = Config::Servos::PARK_PAN_DEG,
               float initTiltDeg = Config::Servos::PARK_TILT_DEG,
               bool attachOnBoot = true);

    /**
     * @brief Gently slew ONLY the Tilt servo to targetTiltDeg (Pan stays detached, kicks watchdog)
     * Used by Step 5 safe 2.5 deg tilt probe and closed-loop homing to vertical.
     */
    void moveTiltSingleBlocking(float targetTiltDeg, float speedDegPerSec = Config::Homing::HOMING_SLEW_DEG_PER_SEC);

    /**
     * @brief Gently slew ONLY the Pan servo to targetPanDeg (Tilt stays detached, kicks watchdog)
     * Used by Step 5 compass yaw sweep and East homing.
     */
    void movePanSingleBlocking(float targetPanDeg, float speedDegPerSec = Config::Homing::HOMING_SLEW_DEG_PER_SEC);

    /**
     * @brief Periodic non-blocking step routine (called at 50 Hz from scheduler)
     * Smoothly steps current angles toward target angles using configured slew rate.
     * @param outState Populated ServoState structure with current angles and motion status
     */
    void update(ServoState &outState);

    /**
     * @brief Commanded target angles
     * @param targetPanDeg Commanded Azimuth/Pan in degrees (clamped to limits)
     * @param targetTiltDeg Commanded Elevation/Tilt in degrees (clamped to limits)
     */
    void setTargetAngles(float targetPanDeg, float targetTiltDeg);

    /**
     * @brief Command the tracker to safe stow / night parking position
     */
    void park();

    /**
     * @brief Immediately detach both servo PWM outputs (Phase 9: before the MCU sleeps)
     * A new setTargetAngles() beyond the deadband re-attaches automatically.
     */
    void forceDetach();

    /**
     * @brief Re-attach and re-drive the servos at their current angle (Phase 9 move retry)
     */
    void reassert();
    /**
     * @brief Enable or disable automatic detachment after reaching target to save battery
     * @param enable If true, detaches PWM when stationary
     * @param timeoutMs Delay in milliseconds before detaching (default: 2000 ms)
     */
    void setAutoDetach(bool enable, uint32_t timeoutMs = 2000);

    /**
     * @brief Invert servo directions for mechanical mounting calibration
     */
    void setInverted(bool panInverted, bool tiltInverted);
    void setPanInvertedSmooth(bool panInverted);
    bool isPanInverted() const { return m_panInverted; }
    bool isTiltInverted() const { return m_tiltInverted; }

    /**
     * @brief Configure maximum speed (Degrees per second)
     */
    void setMaxSpeed(float degPerSec) { m_maxSpeedDegPerSec = degPerSec; }

    bool isMoving() const { return m_isMoving; }
    MovePhase getMovePhase() const { return m_movePhase; }
    float getCurrentPan() const { return m_currentPanDeg; }
    float getCurrentTilt() const { return m_currentTiltDeg; }
    float getTargetPan() const { return m_targetPanDeg; }
    float getTargetTilt() const { return m_targetTiltDeg; }

private:
    uint8_t  m_panPin;
    uint8_t  m_tiltPin;
    bool     m_initialized;
    bool     m_attached;
    bool     m_panAttached;
    bool     m_tiltAttached;
    bool     m_autoDetachEnabled;
    uint32_t m_autoDetachTimeoutMs;
    uint32_t m_stationaryStartMs;

    bool     m_panInverted;
    bool     m_tiltInverted;

    float    m_targetPanDeg;
    float    m_targetTiltDeg;
    float    m_currentPanDeg;
    float    m_currentTiltDeg;
    float    m_maxSpeedDegPerSec;

    uint32_t  m_lastStepMs;
    uint32_t  m_yawPhaseStartMs;
    MovePhase m_movePhase;
    bool      m_isMoving;
    bool      m_reassertPending;

#if HAS_ARDUINO_SERVO
    Servo m_panServo;
    Servo m_tiltServo;
#endif

    void attachPanServo();
    void attachTiltServo();
    void detachPanServo();
    void detachTiltServo();
    void attachServos();
    void detachServos();
    void writeRawPan(float panDeg);
    void writeRawTilt(float tiltDeg);
    void writeRawServos(float panDeg, float tiltDeg);
    static float clamp(float value, float minVal, float maxVal);
};

extern ServoController g_servoController;
