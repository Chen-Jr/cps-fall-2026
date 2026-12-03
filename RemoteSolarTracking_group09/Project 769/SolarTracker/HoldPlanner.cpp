#include "HoldPlanner.h"
#include <math.h>

namespace {
    constexpr float HP_DEG2RAD = 0.017453292519943295f;
    constexpr float HP_RAD2DEG = 57.29577951308232f;

    // Days since 1970-01-01 for a civil date (proleptic Gregorian). H. Hinnant's algorithm.
    int32_t daysFromCivil(int32_t y, uint32_t m, uint32_t d) {
        y -= (m <= 2) ? 1 : 0;
        const int32_t era = (y >= 0 ? y : y - 399) / 400;
        const uint32_t yoe = (uint32_t)(y - era * 400);
        const uint32_t doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1;
        const uint32_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
        return era * 146097 + (int32_t)doe - 719468;
    }

    void civilFromDays(int32_t z, int32_t &y, uint32_t &m, uint32_t &d) {
        z += 719468;
        const int32_t era = (z >= 0 ? z : z - 146096) / 146097;
        const uint32_t doe = (uint32_t)(z - era * 146097);
        const uint32_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
        y = (int32_t)yoe + era * 400;
        const uint32_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
        const uint32_t mp = (5 * doy + 2) / 153;
        d = doy - (153 * mp + 2) / 5 + 1;
        m = mp < 10 ? mp + 3 : mp - 9;
        y += (m <= 2) ? 1 : 0;
    }

    float clampf(float v, float lo, float hi) {
        return v < lo ? lo : (v > hi ? hi : v);
    }
}

SystemDateTime HoldPlanner::addSeconds(const SystemDateTime &now, uint32_t seconds) {
    uint32_t sod = (uint32_t)now.hour * 3600UL + (uint32_t)now.minute * 60UL + now.second + seconds;
    int32_t  days = daysFromCivil(now.year, now.month, now.day) + (int32_t)(sod / 86400UL);
    sod %= 86400UL;

    int32_t  y; uint32_t m, d;
    civilFromDays(days, y, m, d);

    SystemDateTime out;
    out.year    = (uint16_t)y;
    out.month   = (uint8_t)m;
    out.day     = (uint8_t)d;
    out.hour    = (uint8_t)(sod / 3600UL);
    out.minute  = (uint8_t)((sod % 3600UL) / 60UL);
    out.second  = (uint8_t)(sod % 60UL);
    out.isValid = now.isValid;
    return out;
}

float HoldPlanner::angleBetweenDeg(float az1Deg, float el1Deg, float az2Deg, float el2Deg) {
    const float e1 = el1Deg * HP_DEG2RAD;
    const float e2 = el2Deg * HP_DEG2RAD;
    const float da = (az1Deg - az2Deg) * HP_DEG2RAD;
    float c = sinf(e1) * sinf(e2) + cosf(e1) * cosf(e2) * cosf(da);
    c = clampf(c, -1.0f, 1.0f);
    return acosf(c) * HP_RAD2DEG;
}

float HoldPlanner::halfSweepDeg(float floorEfficiency, float derateOffsetDeg) {
    const float eta   = clampf(floorEfficiency, 0.5f, 0.999f);
    const float theta = acosf(eta) * HP_RAD2DEG;
    const float d     = clampf(derateOffsetDeg, 0.0f, Config::StepHold::DERATE_OFFSET_MAX_DEG);
    const float rest  = theta * theta - d * d;
    return rest > 0.0f ? sqrtf(rest) : 0.0f;
}

HoldPlan HoldPlanner::plan(const SystemDateTime &now, float floorEfficiency, float derateOffsetDeg,
                           uint32_t maxHoldSec) {
    HoldPlan p = {};
    p.valid = false;

    if (!now.isValid) return p;

    const SolarPosition s0 = g_sunTracker.calculate(now);
    if (!s0.isValid) return p;

    p.valid = true;

    // -------------------------------------------------------------------------
    // Night: find the next sunrise and sleep until then (capped, so we re-check)
    // -------------------------------------------------------------------------
    if (!s0.isSunAboveHorizon) {
        p.isNight = true;
        uint32_t wake = Config::StepHold::NIGHT_MAX_SLEEP_SEC;
        for (uint32_t t = Config::StepHold::SEARCH_STEP_SEC; t <= 86400UL; t += Config::StepHold::SEARCH_STEP_SEC) {
            const SolarPosition s = g_sunTracker.calculate(addSeconds(now, t));
            if (s.isValid && s.elevationDeg > Config::StepHold::SUNRISE_ELEV_DEG) {
                if (t < wake) wake = t;
                break;
            }
        }
        p.holdSec = wake;
        return p;
    }

    // -------------------------------------------------------------------------
    // Day: longest hold T where the mid-hold target stays within theta_eff of the sun
    // at both the start and the end of the hold.
    // -------------------------------------------------------------------------
    p.isNight   = false;
    p.derateDeg = clampf(derateOffsetDeg, 0.0f, Config::StepHold::DERATE_OFFSET_MAX_DEG);
    p.halfSweepDeg = halfSweepDeg(floorEfficiency, p.derateDeg);

    uint32_t best = 0;
    for (uint32_t T = Config::StepHold::SEARCH_STEP_SEC; T <= maxHoldSec;
         T += Config::StepHold::SEARCH_STEP_SEC) {
        const SolarPosition sEnd = g_sunTracker.calculate(addSeconds(now, T));
        if (!sEnd.isValid || !sEnd.isSunAboveHorizon) break;             // Do not plan past sunset

        const SolarPosition sMid = g_sunTracker.calculate(addSeconds(now, T / 2));
        if (!sMid.isValid) break;

        const float errStart = angleBetweenDeg(sMid.azimuthDeg, sMid.elevationDeg, s0.azimuthDeg,   s0.elevationDeg);
        const float errEnd   = angleBetweenDeg(sMid.azimuthDeg, sMid.elevationDeg, sEnd.azimuthDeg, sEnd.elevationDeg);
        if (errStart > p.halfSweepDeg || errEnd > p.halfSweepDeg) break; // Error grows with T: stop

        best = T;
    }
    if (best < Config::StepHold::MIN_HOLD_SEC) best = Config::StepHold::MIN_HOLD_SEC;

    // Target = sun at the middle of the hold (this is the "lead" offset), plus the derate offset
    SolarPosition sTarget = g_sunTracker.calculate(addSeconds(now, best / 2));
    if (!sTarget.isValid || !sTarget.isSunAboveHorizon) sTarget = s0; // Near sunset: aim at the sun now

    p.holdSec     = best;
    p.targetAzDeg = sTarget.azimuthDeg;
    p.targetElDeg = clampf(sTarget.elevationDeg + p.derateDeg, 0.0f, 90.0f);
    return p;
}

HoldPlanner::NextWake HoldPlanner::nextWake(uint32_t remainingPlanSec, bool isNight) {
    NextWake nw = { remainingPlanSec, WAKE_PLAN };

    if (!Config::StepHold::POSITION_CHECK_ENABLED || remainingPlanSec == 0) {
        return nw;
    }

    if (!isNight) {
        // Daytime hold: wake every 15 minutes (900 s) for position & environment assurance.
        // Avoid scheduling a tiny check right before the plan deadline (< 60 s margin).
        const uint32_t interval = Config::StepHold::CHECK_INTERVAL_DAY_SEC;
        if (remainingPlanSec > interval + 60UL) {
            nw.sleepSec = interval;
            nw.kind     = WAKE_CHECK;
        }
    } else {
        // Night stow: wake every 60 minutes, plus a pre-sunrise check 15 min before sunrise
        const uint32_t lead = Config::StepHold::PRE_SUNRISE_CHECK_LEAD_SEC;
        const uint32_t interval = Config::StepHold::CHECK_INTERVAL_NIGHT_SEC;

        if (remainingPlanSec > lead && (remainingPlanSec - lead) <= interval) {
            // Schedule the pre-sunrise check at (sunrise - 15 min)
            nw.sleepSec = remainingPlanSec - lead;
            nw.kind     = WAKE_CHECK;
        } else if (remainingPlanSec > interval + 60UL) {
            nw.sleepSec = interval;
            nw.kind     = WAKE_CHECK;
        }
    }

    return nw;
}

HoldPlanner::CheckDecision HoldPlanner::evaluateCheck(float measuredPitchDeg, bool imuValid,
                                                      float recordedTiltDeg, bool hasRecord,
                                                      float targetTiltDeg, float toleranceDeg) {
    // 1. Compare recorded servo position vs current target servo position
    if (!hasRecord || fabsf(recordedTiltDeg - targetTiltDeg) > toleranceDeg) {
        return CHECK_MOVE_TO_TARGET;
    }

    // 2. Compare current IMU elevation/pitch vs expected elevation for the recorded tilt servo angle
    //    (With IMU_MOUNT_Y_DOWN_Z_FRONT = true, atan2(az, -ay) already spans 0..180 deg directly.)
    if (imuValid) {
        const float expectedPitchDeg = (!Config::Homing::IMU_MOUNT_Y_DOWN_Z_FRONT && recordedTiltDeg > 90.0f)
                                           ? (180.0f - recordedTiltDeg)
                                           : recordedTiltDeg;
        if (fabsf(measuredPitchDeg - expectedPitchDeg) > toleranceDeg) {
            return CHECK_REASSERT;
        }
    }

    return CHECK_OK;
}

bool HoldPlanner::needsReplan(bool wasOverheating, bool nowOverheating,
                              bool wasLowBatt,     bool nowLowBatt,
                              bool wasCritical,    bool nowCritical) {
    return (wasOverheating != nowOverheating) ||
           (wasLowBatt     != nowLowBatt)     ||
           (wasCritical    != nowCritical);
}
