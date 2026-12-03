#include "Kinematics.h"
#include <math.h>

Kinematics g_kinematics;

namespace {
    constexpr float K_DEG2RAD = 0.017453292519943295f;
    bool  s_yaw180Mode = Config::Kin::DEFAULT_YAW_180_MODE;
    float s_yawServo0PanelDeg = Config::Kin::DEFAULT_YAW_180_MODE
                                    ? Config::Kin::YAW_180_SERVO0_PANEL_DEG
                                    : Config::Kin::YAW_SERVO0_PANEL_DEG;

    float clampf(float v, float lo, float hi) {
        if (v < lo) return lo;
        if (v > hi) return hi;
        return v;
    }
}

void Kinematics::setYaw180Mode(bool enable, bool resetDefaultZero) {
    s_yaw180Mode = enable;
    if (resetDefaultZero) {
        s_yawServo0PanelDeg = enable
                                  ? Config::Kin::YAW_180_SERVO0_PANEL_DEG
                                  : Config::Kin::YAW_SERVO0_PANEL_DEG;
    }
}

bool Kinematics::isYaw180Mode() {
    return s_yaw180Mode;
}

float Kinematics::activeYawGearRatio() {
    return s_yaw180Mode ? Config::Kin::YAW_180_GEAR_RATIO : Config::Kin::YAW_GEAR_RATIO;
}

void Kinematics::setYawServo0PanelDeg(float deg) {
    float r = fmodf(deg, 360.0f);
    if (r < 0.0f) r += 360.0f;
    s_yawServo0PanelDeg = r;
}

float Kinematics::getYawServo0PanelDeg() {
    return s_yawServo0PanelDeg;
}

Kinematics::Kinematics()
    : m_flipped(false), m_lastSigma(1.0f), m_lastLambda2(0.0f),
      m_lastSolution{0.0f, 0.0f, 0.0f, 0.0f, false} {
}

// -----------------------------------------------------------------------------
// Servo <-> panel space
// -----------------------------------------------------------------------------
float Kinematics::yawToServo(float panelYawDeg) {
    const float gear    = activeYawGearRatio();
    const float yawSpan = gear * (Config::Servos::PAN_MAX_DEG - Config::Servos::PAN_MIN_DEG);
    float offset = panelYawDeg - s_yawServo0PanelDeg;
    if (s_yaw180Mode) {
        offset = fmodf(offset, 360.0f);
        if (offset < 0.0f) offset += 360.0f;
        // Midpoint of unreachable back-arc (yawSpan..360) is 270 deg in 180-deg mode:
        // angles in (270..360) lie just below the 0-deg East stop, so clamp to 0 deg instead of 180 deg!
        if (offset > 0.5f * (yawSpan + 360.0f)) {
            offset -= 360.0f;
        }
    }
    return clampf(offset / gear,
                  Config::Servos::PAN_MIN_DEG, Config::Servos::PAN_MAX_DEG);
}

float Kinematics::servoToYaw(float servoDeg) {
    return servoDeg * activeYawGearRatio() + s_yawServo0PanelDeg;
}

float Kinematics::elevToServo(float panelElevDeg) {
    return clampf(panelElevDeg / Config::Kin::TILT_GEAR_RATIO,
                  Config::Servos::TILT_MIN_DEG, Config::Servos::TILT_MAX_DEG);
}

float Kinematics::servoToElev(float servoDeg) {
    return servoDeg * Config::Kin::TILT_GEAR_RATIO;
}

float Kinematics::normalizeYaw(float yawDeg) {
    const float z = s_yawServo0PanelDeg;
    float r = fmodf(yawDeg - z, 360.0f);
    if (r < 0.0f) r += 360.0f;
    return r + z;
}

void Kinematics::panelNormal(float yawDeg, float elevDeg, float n[3]) {
    const float y = yawDeg * K_DEG2RAD;
    const float e = elevDeg * K_DEG2RAD;
    n[0] = cosf(e) * sinf(y);
    n[1] = cosf(e) * cosf(y);
    n[2] = sinf(e);
}

// -----------------------------------------------------------------------------
// Damped least squares helpers
// -----------------------------------------------------------------------------
float Kinematics::sigmaMin(float elevDeg) {
    return fabsf(cosf(elevDeg * K_DEG2RAD));
}

float Kinematics::dampingLambda2(float elevDeg) {
    const float sigma = sigmaMin(elevDeg);
    const float eps   = Config::Kin::DLS_SIGMA_EPS;
    if (sigma >= eps) return 0.0f;
    const float r = sigma / eps;
    return Config::Kin::DLS_LAMBDA2_MAX * (1.0f - r * r);
}

// -----------------------------------------------------------------------------
// Branch selection
// -----------------------------------------------------------------------------
float Kinematics::branchCost(float yawDeg, float elevDeg, float curPanServoDeg, float curTiltServoDeg) {
    // Travel in servo degrees (the slew limiter is applied per servo in servo degrees)
    float cost = fabsf(yawToServo(yawDeg) - curPanServoDeg) +
                 fabsf(elevToServo(elevDeg) - curTiltServoDeg);

    // Reachable panel yaw span (360 deg in 1:2 mode, 180 deg in 1:1 mode)
    const float yawSpanDeg = activeYawGearRatio() *
                             (Config::Servos::PAN_MAX_DEG - Config::Servos::PAN_MIN_DEG);
    const float yawFromStop = yawDeg - s_yawServo0PanelDeg; // 0..360
    if (yawFromStop > yawSpanDeg + 0.05f) {
        // Branch is outside mechanical yaw range (in 180-deg mode) -> force the opposite branch!
        return 1e6f + (yawFromStop - yawSpanDeg);
    }

    // Stay away from the yaw hard-stop seam
    if (yawFromStop < Config::Kin::SEAM_MARGIN_DEG ||
        yawFromStop > yawSpanDeg - Config::Kin::SEAM_MARGIN_DEG) {
        cost += Config::Kin::BRANCH_SEAM_PENALTY;
    }

    // Stay away from the elevation limits
    if (elevDeg < Config::Kin::ELEV_LIMIT_MARGIN_DEG ||
        elevDeg > 180.0f - Config::Kin::ELEV_LIMIT_MARGIN_DEG) {
        cost += Config::Kin::BRANCH_LIMIT_PENALTY;
    }
    return cost;
}

KinematicsSolution Kinematics::solve(float desiredAzDeg, float desiredElDeg,
                                     float curPanServoDeg, float curTiltServoDeg) {
    // Keyhole path offset: never aim above the cap so yaw cannot be asked to spin near zenith
    const float el = clampf(desiredElDeg, 0.0f, Config::Kin::KEYHOLE_MAX_ELEV_DEG);

    // Branch A: (yaw, e)          Branch B: (yaw + 180, 180 - e)  -> same panel normal
    const float yawA = normalizeYaw(desiredAzDeg);
    const float elA  = el;
    const float yawB = normalizeYaw(desiredAzDeg + 180.0f);
    const float elB  = 180.0f - el;

    float costA = branchCost(yawA, elA, curPanServoDeg, curTiltServoDeg);
    float costB = branchCost(yawB, elB, curPanServoDeg, curTiltServoDeg);

    // Hysteresis: prefer to stay on the current branch to avoid chattering
    if (m_flipped) costA += Config::Kin::BRANCH_HYSTERESIS;
    else           costB += Config::Kin::BRANCH_HYSTERESIS;

    m_flipped = (costB < costA);

    KinematicsSolution sol;
    sol.flipped      = m_flipped;
    sol.yawDeg       = m_flipped ? yawB : yawA;
    sol.elevDeg      = m_flipped ? elB  : elA;
    sol.panServoDeg  = yawToServo(sol.yawDeg);
    sol.tiltServoDeg = elevToServo(sol.elevDeg);
    m_lastSolution   = sol;
    return sol;
}

// -----------------------------------------------------------------------------
// Full step: branch + DLS damping + dead zone
// -----------------------------------------------------------------------------
bool Kinematics::compute(float desiredAzDeg, float desiredElDeg,
                         float curPanServoDeg, float curTiltServoDeg, bool lowBattery,
                         float &outPanServoDeg, float &outTiltServoDeg) {
    const KinematicsSolution sol = solve(desiredAzDeg, desiredElDeg, curPanServoDeg, curTiltServoDeg);

    // Joint-space error. Yaw is UNWRAPPED (plain subtraction, never modulo): the servo travels
    // the long way if needed and is never driven through the 360 -> 0 hard stop.
    const float dPan  = sol.panServoDeg  - curPanServoDeg;
    const float dTilt = sol.tiltServoDeg - curTiltServoDeg;

    // Jacobian conditioning at the CURRENT pose
    const float curElev = servoToElev(curTiltServoDeg);
    const float sigma   = sigmaMin(curElev);
    const float lambda2 = dampingLambda2(curElev);
    m_lastSigma   = sigma;
    m_lastLambda2 = lambda2;

    // Dead zone (panel degrees): widens near vertical and on low battery
    float dzYaw  = Config::Kin::DEADZONE_YAW_DEG;
    float dzElev = Config::Kin::DEADZONE_ELEV_DEG;
    if (sigma < Config::Kin::DLS_SIGMA_EPS) {
        dzYaw += Config::Kin::DEADZONE_SINGULAR_EXTRA * (1.0f - sigma / Config::Kin::DLS_SIGMA_EPS);
    }
    if (lowBattery) {
        dzYaw  *= Config::Kin::DEADZONE_LOWBATT_SCALE;
        dzElev *= Config::Kin::DEADZONE_LOWBATT_SCALE;
    }

    const float errYawPanel  = fabsf(dPan) * activeYawGearRatio();
    const float errElevPanel = fabsf(dTilt) * Config::Kin::TILT_GEAR_RATIO;
    if (errYawPanel < dzYaw && errElevPanel < dzElev) {
        return false; // Inside dead zone: hold position
    }

    // DLS gains (orthogonal Jacobian columns -> per-axis)
    const float s2       = sigma * sigma;
    const float gainYaw  = s2 / (s2 + lambda2);
    const float gainElev = 1.0f / (1.0f + lambda2);

    outPanServoDeg  = curPanServoDeg  + gainYaw  * dPan;
    outTiltServoDeg = curTiltServoDeg + gainElev * dTilt;
    return true;
}

