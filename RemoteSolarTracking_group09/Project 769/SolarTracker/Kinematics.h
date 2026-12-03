#pragma once

#include <Arduino.h>
#include "Config.h"

/**
 * @brief Result of one kinematic solve
 */
struct KinematicsSolution {
    float yawDeg;         // Selected panel yaw (unwrapped, in [YAW_SERVO0_PANEL_DEG, +360))
    float elevDeg;        // Selected panel elevation (0..180)
    float panServoDeg;    // Yaw servo target (0..180)
    float tiltServoDeg;   // Tilt servo target (0..180)
    bool  flipped;        // true = flipped branch (yaw + 180, 180 - e)
};

/**
 * @brief Dual-axis kinematics: sun direction -> servo angles, singularity safe
 *
 * Panel normal n(yaw, e) = [cos e sin yaw, cos e cos yaw, sin e] (x East, y North, z Up).
 *
 * Handles the three singularities of the mount:
 *  1. Two ways to point the same direction: (yaw, e) == (yaw+180, 180-e). Both branches are
 *     scored (servo travel + seam / limit penalties + hysteresis) and the cheaper is used.
 *  2. Yaw hard-stop seam: yaw is always kept UNWRAPPED in [Z, Z+360). Nothing ever takes the
 *     "shortest way" across 360 -> 0, so the servo is never driven through its hard stop.
 *  3. Near-vertical keyhole: panel elevation is capped (path offset) and the yaw step is
 *     attenuated by damped least squares (DLS), with a dead zone that widens near vertical.
 *
 * The Jacobian J = dn/d[yaw, e] has orthogonal columns (|dn/dyaw| = cos e, |dn/de| = 1) so
 * DLS reduces to a per-axis gain: gain_yaw = cos^2 e / (cos^2 e + lambda^2),
 * gain_elev = 1 / (1 + lambda^2), with sigma_min = |cos e|.
 */
class Kinematics {
public:
    Kinematics();

    /**
     * @brief Compute the servo command for a desired panel normal direction
     * @param desiredAzDeg   Desired normal azimuth (clockwise from North, any range)
     * @param desiredElDeg   Desired normal elevation (0..90, e.g. sun elevation + derate offset)
     * @param curPanServoDeg Current yaw servo angle
     * @param curTiltServoDeg Current tilt servo angle
     * @param lowBattery     Widen the dead zone to save energy
     * @param outPanServoDeg  Commanded yaw servo angle (valid if function returns true)
     * @param outTiltServoDeg Commanded tilt servo angle (valid if function returns true)
     * @return false if the error is inside the dead zone (do not move)
     */
    bool compute(float desiredAzDeg, float desiredElDeg,
                 float curPanServoDeg, float curTiltServoDeg, bool lowBattery,
                 float &outPanServoDeg, float &outTiltServoDeg);

    /** @brief Branch/target selection only (no damping, no dead zone) */
    KinematicsSolution solve(float desiredAzDeg, float desiredElDeg,
                             float curPanServoDeg, float curTiltServoDeg);

    // Conversions between servo space and panel space
    static float yawToServo(float panelYawDeg);
    static float servoToYaw(float servoDeg);
    static float elevToServo(float panelElevDeg);
    static float servoToElev(float servoDeg);

    /** @brief Wrap a yaw into [yawServo0PanelDeg, +360) (reachable range, no seam crossing) */
    static float normalizeYaw(float yawDeg);

    /** @brief Runtime calibration of mechanical yaw zero (Step 5 compass commissioning) */
    static void  setYawServo0PanelDeg(float deg);
    static float getYawServo0PanelDeg();

    /** @brief Switch between 360-deg (1:2 gear) and 180-deg (1:1 direct, East..South..West + flip) yaw mode */
    static void  setYaw180Mode(bool enable, bool resetDefaultZero = true);
    static bool  isYaw180Mode();
    static float activeYawGearRatio();

    /** @brief Reset branch hysteresis state (used by DemoRunner for deterministic waypoint demos) */
    void resetBranch(bool flipped = false) { m_flipped = flipped; }

    /** @brief Fill n[3] = [x East, y North, z Up] for a panel pose */
    static void  panelNormal(float yawDeg, float elevDeg, float n[3]);

    /** @brief Smallest singular value of the Jacobian (= |cos e|) */
    static float sigmaMin(float elevDeg);

    /** @brief DLS damping lambda^2 for a given elevation */
    static float dampingLambda2(float elevDeg);

    // Diagnostics of the last compute()
    bool  isFlipped() const        { return m_flipped; }
    float lastSigmaMin() const     { return m_lastSigma; }
    float lastLambda2() const      { return m_lastLambda2; }
    const KinematicsSolution &lastSolution() const { return m_lastSolution; }

private:
    bool  m_flipped;
    float m_lastSigma;
    float m_lastLambda2;
    KinematicsSolution m_lastSolution;

    static float branchCost(float yawDeg, float elevDeg, float curPanServoDeg, float curTiltServoDeg);
};

extern Kinematics g_kinematics;

