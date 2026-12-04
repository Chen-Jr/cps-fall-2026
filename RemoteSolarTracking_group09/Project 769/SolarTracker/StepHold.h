#pragma once

#include <Arduino.h>
#include "Config.h"
#include "Types.h"
#include "HoldPlanner.h"

/**
 * @brief Step-and-Hold low-power scheduler (Phase 9 & Phase 9b)
 *
 * Replaces continuous tracking with: wake -> plan -> move -> short BLE window -> sleep,
 * plus a 15-minute position assurance wake during sleep (Phase 9b):
 *
 *   WAKE_SETTLE : sensors/RTC tasks refresh for a moment after a plan wake
 *   PLAN        : HoldPlanner picks a target that leads the sun and a computed hold time
 *   MOVING      : servo power on; TrackingController drives the kinematics solver to the target
 *   SETTLE      : mechanical settle (+ optional IMU verify with one retry, then park), records pose
 *   AWAKE       : BLE window for the Pi (stays up while connected / USB terminal open)
 *   SLEEPING    : peripherals powered down, servos detached, BLE off, RTC alarm armed for nextWake
 *                 (either a 15-min WAKE_CHECK or the final WAKE_PLAN);
 *                 the main loop only calls sleepSlice() (short sleeps + watchdog kicks)
 *   CHECK_WAKE  : 15-minute position assurance check during sleep:
 *                 samples IMU + temp + battery, compares (current IMU vs last recorded vs target),
 *                 re-asserts servos (Yaw first, Tilt second) if disturbed, and returns to sleep.
 */
class StepHold {
public:
    enum State : uint8_t {
        SH_DISABLED = 0,
        SH_WAKE_SETTLE,
        SH_PLAN,
        SH_MOVING,
        SH_SETTLE,
        SH_AWAKE,
        SH_SLEEPING,
        SH_CHECK_WAKE
    };

    StepHold();

    /** @brief Apply the compile-time default (Config::Features::ENABLE_STEP_HOLD) */
    void begin();

    /** @brief Runtime enable/disable. Disabling returns to continuous tracking. */
    void setEnabled(bool enable);
    bool isEnabled() const { return m_enabled; }

    /**
     * @brief Cheap state-machine step; call every loop() pass after the task scheduler
     * @param telemetry Master telemetry (read for battery / thermal / servo / IMU flags)
     */
    void update(SystemTelemetry &telemetry);

    /** @brief True while the MCU should be sleeping (loop() then calls sleepSlice() only) */
    bool isSleeping() const { return m_enabled && m_state == SH_SLEEPING; }

    /** @brief One short sleep slice: kicks the watchdog, checks wake conditions, may wake up */
    void sleepSlice();

    /** @brief True if TrackingController should follow the plan target instead of the live sun */
    bool hasPlan() const { return m_enabled && m_hasPlan && !m_park; }

    /** @brief True if the plan says the panel should be parked (night / critical battery) */
    bool wantsPark() const { return m_enabled && m_park; }

    float planTargetAzDeg() const { return m_targetAzDeg; }
    float planTargetElDeg() const { return m_targetElDeg; }
    uint32_t planHoldSec() const  { return m_holdSec; }
    State getState() const { return m_state; }
    HoldPlanner::WakeKind getNextWakeKind() const { return m_nextWakeKind; }

private:
    bool     m_enabled;
    State    m_state;
    uint32_t m_stateSinceMs;

    bool     m_hasPlan;
    bool     m_park;
    bool     m_planFailed;
    float    m_targetAzDeg;
    float    m_targetElDeg;
    uint32_t m_holdSec;
    uint32_t m_deadlineMs;           // millis() at which the full hold plan ends
    uint32_t m_wakeDeadlineMs;       // millis() at which the next wake (15-min check or plan) ends
    uint32_t m_sleepStartMs;
    SystemDateTime m_wakeTime;       // RTC time of the next wake (for the DS3231 alarm)
    HoldPlanner::WakeKind m_nextWakeKind;
    bool     m_fromCheckCorrection;  // True when a 15-min check triggered a corrective move

    // Snapshot of environment flags when the plan was made (for HoldPlanner::needsReplan)
    bool     m_planWasOverheating;
    bool     m_planWasLowBatt;
    bool     m_planWasCritical;
    bool     m_planWasPowerSaveML;

    uint32_t m_awakeSinceMs;
    uint32_t m_lastConnectedMs;
    uint8_t  m_verifyRetries;

    void changeState(State s);
    void doPlan(SystemTelemetry &t);
    void doCheckWake(SystemTelemetry &t);
    bool tryEnterSleep(const SystemTelemetry &t);
    void wakeUp(HoldPlanner::WakeKind kind);
    void powerServoRail(bool on);
    void exitStepHold();
    bool holdElapsed() const;
    bool wakeDeadlineElapsed() const;
};

extern StepHold g_stepHold;

