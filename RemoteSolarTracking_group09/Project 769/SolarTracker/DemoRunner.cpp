#include "DemoRunner.h"
#include "Kinematics.h"
#include "PositionGuard.h"
#include "ServoController.h"
#include "StepHold.h"
#include "TrackingController.h"

DemoRunner g_demoRunner;

static const DemoRunner::Waypoint DEMO_WAYPOINTS[] = {
    // WP 1: Morning East baseline acquisition
    {100.0f, 30.0f, Config::Demo::STEP_SLEEP_MS, false, true,
     "WP1 Morning East (Az=100, El=30)"},
    // WP 2: Singularity #3 — Near-Vertical Keyhole (El=89 clamped to 85 deg +
    // DLS damping)
    {180.0f, 89.0f, Config::Demo::STEP_SLEEP_MS, false, false,
     "WP2 Singularity #3 Keyhole (Az=180, El=89 -> Clamped 85 deg + DLS)"},
    // WP 3: Singularity #1 — Dual-Branch Flip near Seam (Az=10, El=65 ->
    // Flipped Yaw=190, Tilt=115)
    {10.0f, 65.0f, Config::Demo::STEP_SLEEP_MS, false, false,
     "WP3 Singularity #1 Dual-Branch Flip (Az=10, El=65 -> Flipped Yaw=190, "
     "Tilt=115)"},
    // WP 4: Afternoon West tracking (return to upright Branch A)
    {260.0f, 25.0f, Config::Demo::STEP_SLEEP_MS, false, true,
     "WP4 Afternoon West (Az=260, El=25 -> Unflipped Branch A)"},
    // WP 5: Singularity #2 — Night Reset / East Homing via the Long Way (260 ->
    // 180 -> 90, never crosses stop)
    {Config::Demo::NIGHT_HOME_PANEL_YAW_DEG,
     Config::Demo::NIGHT_HOME_PANEL_ELEV_DEG, Config::Demo::NIGHT_SLEEP_MS,
     true, true,
     "WP5 Singularity #2 Night Home Long-Way Reset (260->180->90 East "
     "Vertical, 60s Sleep)"}};

static constexpr uint8_t DEMO_WAYPOINT_COUNT =
    sizeof(DEMO_WAYPOINTS) / sizeof(DEMO_WAYPOINTS[0]);

DemoRunner::DemoRunner()
    : m_active(false), m_stepHoldWasEnabled(false), m_savedYawZeroDeg(0.0f),
      m_wpIndex(0), m_phase(DEMO_INACTIVE), m_phaseStartMs(0),
      m_currentSleepDurationMs(Config::Demo::STEP_SLEEP_MS) {}

void DemoRunner::begin() {
  m_active = false;
  m_phase = DEMO_INACTIVE;
  if (Config::Demo::ENABLE_ON_BOOT) {
    setActive(true);
  }
}

uint8_t DemoRunner::getWaypointCount() { return DEMO_WAYPOINT_COUNT; }

const DemoRunner::Waypoint &DemoRunner::getWaypoint(uint8_t idx) {
  if (idx >= DEMO_WAYPOINT_COUNT)
    idx = 0;
  return DEMO_WAYPOINTS[idx];
}

uint32_t DemoRunner::getRemainingSleepSec() const {
  if (!m_active || m_phase != DEMO_HOLD_SLEEP)
    return 0;
  const uint32_t elapsed = millis() - m_phaseStartMs;
  if (elapsed >= m_currentSleepDurationMs)
    return 0;
  return (m_currentSleepDurationMs - elapsed) / 1000UL;
}

void DemoRunner::setActive(bool active) {
  if (active == m_active)
    return;
  m_active = active;

  if (active) {
    // Pause normal StepHold sleep scheduler and manual override while Demo Mode
    // runs
    m_stepHoldWasEnabled = g_stepHold.isEnabled();
    if (m_stepHoldWasEnabled) {
      g_stepHold.setEnabled(false);
    }
    g_trackingController.setManualOverride(false);

    // Use textbook mechanical assembly zero (90 deg East in 180-deg mode, 0 deg
    // North in 360-deg mode) during the fixed-path showcase so stale indoor
    // compass offsets never skew WP1..WP5 away from the sky-dome graphic.
    m_savedYawZeroDeg = Kinematics::getYawServo0PanelDeg();
    Kinematics::setYawServo0PanelDeg(
        Kinematics::isYaw180Mode() ? Config::Kin::YAW_180_SERVO0_PANEL_DEG
                                   : Config::Kin::YAW_SERVO0_PANEL_DEG);
    g_kinematics.resetBranch(false);

    m_wpIndex = 0;
    m_phase = DEMO_COMMAND_MOVE;
    m_phaseStartMs = millis();

    Serial.println(F(
        "\n[DEMO] =========================================================="));
    Serial.println(
        F("[DEMO] Phase 11 Fixed-Path & 3-Singularity Demonstration STARTED"));
    Serial.println(
        F("[DEMO] Normal sun tracking paused; ML & BLE telemetry stay live."));
    Serial.println(
        F("[DEMO] =========================================================="));
  } else {
    m_phase = DEMO_INACTIVE;
    Kinematics::setYawServo0PanelDeg(m_savedYawZeroDeg);
    if (m_stepHoldWasEnabled) {
      g_stepHold.setEnabled(true);
    }
    Serial.println(F("\n[DEMO] Phase 11 Demonstration STOPPED. Returning to "
                     "normal solar tracking."));
  }
}

void DemoRunner::update(SystemTelemetry &telemetry) {
  if (!m_active)
    return;

  const uint32_t now = millis();
  const Waypoint &wp = DEMO_WAYPOINTS[m_wpIndex];

  // Report TRACKING_MODE_DEMO and expose current demo waypoint in telemetry.sun
  // so the Raspberry Pi and PC Web Interface can visualize the exact demo path
  telemetry.mode = TRACKING_MODE_DEMO;
  telemetry.sun.azimuthDeg = wp.azDeg;
  telemetry.sun.elevationDeg = wp.elDeg;
  telemetry.sun.zenithDeg = 90.0f - wp.elDeg;
  telemetry.sun.isSunAboveHorizon = !wp.isNightHome;
  telemetry.sun.isValid = true;

  switch (m_phase) {
  case DEMO_INACTIVE:
    m_phase = DEMO_COMMAND_MOVE;
    m_phaseStartMs = now;
    break;

  case DEMO_COMMAND_MOVE: {
    // Solve through Phase 8 Kinematics (supports both 360-deg 1:2 and 180-deg
    // 1:1 yaw modes)
    KinematicsSolution sol;
    if (wp.forceDirectBranch) {
      g_kinematics.resetBranch(false);
      const float clampedEl =
          (wp.elDeg < 0.0f)
              ? 0.0f
              : ((wp.elDeg > Config::Kin::KEYHOLE_MAX_ELEV_DEG)
                     ? Config::Kin::KEYHOLE_MAX_ELEV_DEG
                     : wp.elDeg);
      sol.flipped = false;
      sol.yawDeg = Kinematics::normalizeYaw(wp.azDeg);
      sol.elevDeg = clampedEl;
      sol.panServoDeg = Kinematics::yawToServo(sol.yawDeg);
      sol.tiltServoDeg = Kinematics::elevToServo(sol.elevDeg);
    } else {
      sol = g_kinematics.solve(wp.azDeg, wp.elDeg,
                               g_servoController.getCurrentPan(),
                               g_servoController.getCurrentTilt());
    }

    Serial.print(F("[DEMO "));
    Serial.print(Kinematics::isYaw180Mode() ? F("180-YAW] -> ")
                                            : F("360-YAW] -> "));
    Serial.print(wp.title);
    Serial.print(F(" | Solved Branch: "));
    Serial.print(sol.flipped ? F("FLIPPED (B)") : F("DIRECT (A)"));
    Serial.print(F(" | Sequenced Move: Servo1(Pan)->"));
    Serial.print(sol.panServoDeg, 1);
    Serial.print(F(" deg, then Servo2(Tilt)->"));
    Serial.print(sol.tiltServoDeg, 1);
    Serial.println(F(" deg"));

    // Dispatch to ServoController (always moves Servo 1 Yaw first, then Servo 2
    // Tilt second!)
    g_servoController.setTargetAngles(sol.panServoDeg, sol.tiltServoDeg);
    m_phase = DEMO_WAIT_MOVE_DONE;
    m_phaseStartMs = now;
    break;
  }

  case DEMO_WAIT_MOVE_DONE: {
    // Wait at least 300ms for ServoController to latch the move, then wait
    // until both phases finish
    const bool moveFinished =
        (now - m_phaseStartMs >= 300) && !telemetry.servo.isMoving;
    const bool timedOut =
        (now - m_phaseStartMs >= Config::Demo::MOVE_TIMEOUT_MS);

    if (moveFinished || timedOut) {
      // Record settled pose & both raw + filtered + ML data before simulated
      // sleep, and detach servos to demonstrate zero-holding-current sleep
      g_positionGuard.recordPose(g_servoController.getCurrentPan(),
                                 g_servoController.getCurrentTilt(),
                                 telemetry.imu);
      g_positionGuard.recordSensorData(telemetry);
      if (!Config::Servos::HOLD_BOTH_AFTER_MOVE) {
        g_servoController.forceDetach();
      }

      m_currentSleepDurationMs = wp.sleepMs;
      m_phase = DEMO_HOLD_SLEEP;
      m_phaseStartMs = now;

      Serial.print(F("[DEMO] Reached WP"));
      Serial.print(m_wpIndex + 1);
      Serial.print(F(" (Pan="));
      Serial.print(g_servoController.getCurrentPan(), 1);
      Serial.print(F(" deg, Tilt="));
      Serial.print(g_servoController.getCurrentTilt(), 1);
      Serial.print(F(" deg). Servos detached -> Demo Sleep for "));
      Serial.print(m_currentSleepDurationMs / 1000UL);
      Serial.println(F(" s..."));
    }
    break;
  }

  case DEMO_HOLD_SLEEP: {
    if (now - m_phaseStartMs >= m_currentSleepDurationMs) {
      // Advance to next waypoint (loops back to WP 0 after Night Home)
      m_wpIndex = (m_wpIndex + 1) % DEMO_WAYPOINT_COUNT;
      m_phase = DEMO_COMMAND_MOVE;
      m_phaseStartMs = now;
    }
    break;
  }
  }
}
