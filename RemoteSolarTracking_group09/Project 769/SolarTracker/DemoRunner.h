#pragma once

#include <Arduino.h>
#include "Config.h"
#include "Types.h"

/**
 * @brief Phase 11: Fixed-Path Demonstration & 3-Singularity Avoidance Test Engine
 *
 * When active, overrides the normal astronomical sun-path TrackingController and StepHold
 * scheduler while keeping all sensors, filters, Edge Impulse ML (v1.0.2), and BLE telemetry
 * streaming to the Raspberry Pi & PC Web Interface at 100% normal cadence.
 *
 * Fixed Demo Cycle (5 Waypoints):
 *   WP 1 (East Morning)   : Az=100, El=30  -> Servo 1 (Pan 50) then Servo 2 (Tilt 30)  -> Sleep 15s
 *   WP 2 (Singularity #3) : Az=180, El=89  -> Keyhole cap (El->85) + DLS damping       -> Sleep 15s
 *   WP 3 (Singularity #1) : Az=10,  El=65  -> Dual-branch flip (Yaw 190/Pan 95, El 115)-> Sleep 15s
 *   WP 4 (West Afternoon) : Az=260, El=25  -> Unflip back (Pan 130, Tilt 25)           -> Sleep 15s
 *   WP 5 (Singularity #2) : Az=90,  El=0   -> Night Home East/Vertical via long way    -> Sleep 60s
 *                                             (260->180->90, never crosses 360->0 stop)
 */
class DemoRunner {
public:
    enum Phase : uint8_t {
        DEMO_INACTIVE = 0,
        DEMO_COMMAND_MOVE,
        DEMO_WAIT_MOVE_DONE,
        DEMO_HOLD_SLEEP
    };

    struct Waypoint {
        float       azDeg;             // Simulated sun / target panel azimuth (0..360)
        float       elDeg;             // Simulated sun / target panel elevation (0..90)
        uint32_t    sleepMs;           // Simulated hold/sleep duration after reaching waypoint
        bool        isNightHome;       // True for the final East/Vertical night home waypoint
        bool        forceDirectBranch; // Ensure WP4/WP5 demonstrate return to upright Branch A & long-way unwind
        const char* title;             // Human-readable waypoint & singularity description
    };

    DemoRunner();

    void begin();

    /** @brief Start or stop the Phase 11 fixed-path demonstration loop */
    void setActive(bool active);
    bool isActive() const { return m_active; }

    /**
     * @brief Non-blocking demo state machine update (called from loop() when active)
     * Populates telemetry.mode = TRACKING_MODE_DEMO and telemetry.sun with the demo waypoint
     * so the Raspberry Pi and PC Web UI see the active target, servo motion, and hold state.
     */
    void update(SystemTelemetry &telemetry);

    uint8_t getCurrentWaypointIndex() const { return m_wpIndex; }
    Phase   getPhase() const                { return m_phase; }
    uint32_t getRemainingSleepSec() const;
    static const Waypoint &getWaypoint(uint8_t idx);
    static uint8_t getWaypointCount();

private:
    bool     m_active;
    bool     m_stepHoldWasEnabled;
    float    m_savedYawZeroDeg;
    uint8_t  m_wpIndex;
    Phase    m_phase;
    uint32_t m_phaseStartMs;
    uint32_t m_currentSleepDurationMs;
};

extern DemoRunner g_demoRunner;

