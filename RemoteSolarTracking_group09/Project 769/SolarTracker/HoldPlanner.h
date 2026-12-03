#pragma once

#include <Arduino.h>
#include "Config.h"
#include "Types.h"
#include "SunTracker.h"

/**
 * @brief Result of one step-and-hold planning pass
 */
struct HoldPlan {
    bool     valid;            // false if the time/sun model could not be evaluated
    bool     isNight;          // true: sun below horizon -> park and sleep until sunrise
    float    targetAzDeg;      // Panel-normal target azimuth (sun direction at mid-hold)
    float    targetElDeg;      // Panel-normal target elevation (includes the thermal derate offset)
    uint32_t holdSec;          // Day: hold duration. Night: time until sunrise (capped)
    float    halfSweepDeg;     // Allowed pointing error at the ends of the hold (theta_eff)
    float    derateDeg;        // Thermal tilt-away offset d that was applied
};

/**
 * @brief Step-and-hold planner (Phase 9)
 *
 * Instead of continuous tracking the panel is moved to a target that LEADS the sun and then
 * held while the MCU sleeps. Pointing error vs. efficiency follows the cosine law eta = cos(theta),
 * so an efficiency floor eta_min allows a pointing error of up to theta = acos(eta_min) at both
 * ends of the hold (95 % -> 18.2 deg, 90 % -> 25.8 deg). The target is the sun position at the
 * middle of the hold, which makes efficiency run floor -> 100 % -> floor.
 *
 * The hold time is COMPUTED, not fixed: the sun model is searched forward for the longest T such
 * that the angle between the target and the sun is <= theta at both start and end. The sun's
 * angular rate changes with time of day, season and elevation, so T changes too.
 *
 * Thermal derate shares the budget: with a tilt-away offset d the usable half-sweep shrinks to
 * sqrt(theta^2 - d^2), shortening the hold so the floor still holds.
 *
 * Pure math + the SunTracker model: no hardware access, safe to call from anywhere.
 */
class HoldPlanner {
public:
    /**
     * @brief Kind of upcoming wake event from sleep (Phase 9b)
     *   WAKE_PLAN  : Full hold period elapsed -> recompute plan & move to new sun lead target
     *   WAKE_CHECK : Intermediate 15-minute position assurance tick -> verify IMU & environment
     */
    enum WakeKind : uint8_t {
        WAKE_NONE = 0,
        WAKE_CHECK,
        WAKE_PLAN
    };

    /**
     * @brief Next scheduled wake event returned by nextWake()
     */
    struct NextWake {
        uint32_t sleepSec;   // Seconds until the next wake
        WakeKind kind;       // Whether the wake is an intermediate 15-min check or the plan deadline
    };

    /**
     * @brief Decision returned by evaluateCheck() during a 15-minute position assurance wake
     *   CHECK_OK             : Panel is at the expected position; go straight back to sleep
     *   CHECK_REASSERT       : IMU detected panel was disturbed (> tolerance); re-assert servos
     *   CHECK_MOVE_TO_TARGET : Recorded angle differs from current target; drive to target
     */
    enum CheckDecision : uint8_t {
        CHECK_OK = 0,
        CHECK_REASSERT,
        CHECK_MOVE_TO_TARGET
    };

    /**
     * @brief Plan the next hold (or the night sleep)
     * @param now            Current local date/time (same convention as SunTracker::calculate)
     * @param floorEfficiency Efficiency floor eta_min, e.g. 0.95
     * @param derateOffsetDeg Thermal tilt-away offset to apply (0 if not overheating); capped inside
     * @param maxHoldSec     Upper cap on the hold time (cloud / temperature / safety re-checks)
     */
    static HoldPlan plan(const SystemDateTime &now, float floorEfficiency, float derateOffsetDeg,
                         uint32_t maxHoldSec = Config::StepHold::MAX_HOLD_SEC);

    /**
     * @brief Compute the next wake duration and kind (15-min check vs plan deadline)
     * @param remainingPlanSec Seconds remaining until the full hold plan expires
     * @param isNight          True if currently parked for night stow
     */
    static NextWake nextWake(uint32_t remainingPlanSec, bool isNight);

    /**
     * @brief Compare measured IMU tilt, last recorded servo tilt, and current target servo tilt
     * @param measuredPitchDeg  Current IMU pitch reading in degrees (0 = vertical/horizon, 90 = flat/zenith)
     * @param imuValid          True if the IMU reading is valid
     * @param recordedTiltDeg   Last recorded tilt servo angle before sleep (0..180 deg)
     * @param hasRecord         True if a valid pose record exists in RAM
     * @param targetTiltDeg     Current commanded tilt servo target angle (0..180 deg)
     * @param toleranceDeg      Allowed discrepancy before triggering correction (default 3.0 deg)
     */
    static CheckDecision evaluateCheck(float measuredPitchDeg, bool imuValid,
                                       float recordedTiltDeg, bool hasRecord,
                                       float targetTiltDeg,
                                       float toleranceDeg = Config::StepHold::CHECK_TILT_TOLERANCE_DEG);

    /**
     * @brief Check if thermal derate or battery state changed during a 15-min wake, requiring an early re-plan
     */
    static bool needsReplan(bool wasOverheating, bool nowOverheating,
                            bool wasLowBatt,     bool nowLowBatt,
                            bool wasCritical,    bool nowCritical);

    /** @brief Allowed half-sweep theta_eff = sqrt(acos(eta)^2 - d^2) in degrees */
    static float halfSweepDeg(float floorEfficiency, float derateOffsetDeg);

    /** @brief Angle between two sun directions in degrees */
    static float angleBetweenDeg(float az1Deg, float el1Deg, float az2Deg, float el2Deg);

    /** @brief now + seconds with correct minute / hour / day / month / year rollover */
    static SystemDateTime addSeconds(const SystemDateTime &now, uint32_t seconds);
};
