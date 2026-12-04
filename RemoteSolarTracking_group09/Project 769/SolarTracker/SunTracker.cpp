#include "SunTracker.h"
#include <math.h>

SunTracker g_sunTracker;

SunTracker::SunTracker()
    : m_latitudeDeg(Config::Location::DEFAULT_LATITUDE_DEG),
      m_longitudeDeg(Config::Location::DEFAULT_LONGITUDE_DEG),
      m_timezoneHours(Config::Location::DEFAULT_TIMEZONE_UTC) {
}

void SunTracker::setLocation(float latitudeDeg, float longitudeDeg, float timezoneHours) {
    m_latitudeDeg = latitudeDeg;
    m_longitudeDeg = longitudeDeg;
    m_timezoneHours = timezoneHours;
}

double SunTracker::toRadians(double deg) {
    return deg * (M_PI / 180.0);
}

double SunTracker::toDegrees(double rad) {
    return rad * (180.0 / M_PI);
}

double SunTracker::normalizeDegrees(double deg) {
    double b = deg - 360.0 * floor(deg / 360.0);
    if (b < 0.0) b += 360.0;
    return b;
}

bool SunTracker::isSunUp(float elevationDeg) {
    return elevationDeg > Config::Tracking::SUN_HORIZON_THRESHOLD_DEG;
}

namespace {
    // Sakamoto's algorithm: returns day of week (0 = Sunday, 1 = Monday, ..., 6 = Saturday)
    int dayOfWeek(int y, int m, int d) {
        static const int t[] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
        if (m < 3) y -= 1;
        return (y + y / 4 - y / 100 + y / 400 + t[m - 1] + d) % 7;
    }

    // North America Daylight Saving Time:
    //   Starts: 2nd Sunday of March at 02:00 local time
    //   Ends:   1st Sunday of November at 02:00 local time
    bool isNorthAmericaDST(const SystemDateTime &dt) {
        if (dt.month < 3 || dt.month > 11) return false;
        if (dt.month > 3 && dt.month < 11) return true;

        const int dow1 = dayOfWeek(dt.year, dt.month, 1);
        const int firstSunday = (dow1 == 0) ? 1 : (8 - dow1);

        if (dt.month == 3) {
            const int secondSunday = firstSunday + 7;
            if (dt.day > secondSunday) return true;
            if (dt.day < secondSunday) return false;
            return dt.hour >= 2;
        }
        // dt.month == 11
        if (dt.day < firstSunday) return true;
        if (dt.day > firstSunday) return false;
        return dt.hour < 2;
    }
}

SolarPosition SunTracker::calculate(const SystemDateTime &dt) {
    SolarPosition pos = {
        .azimuthDeg = 0.0f,
        .elevationDeg = 0.0f,
        .zenithDeg = 90.0f,
        .isSunAboveHorizon = false,
        .isValid = false
    };

    if (!dt.isValid) {
        return pos;
    }

    // Apply automatic DST (+1h) when enabled so local wall-clock RTC time stays accurate year-round
    const double effectiveTzHours = (double)m_timezoneHours +
        ((Config::Location::ENABLE_AUTO_DST && isNorthAmericaDST(dt)) ? 1.0 : 0.0);

    // Convert local time to decimal day fraction in UTC
    double localTimeHours = (double)dt.hour + ((double)dt.minute / 60.0) + ((double)dt.second / 3600.0);
    double utcTimeHours   = localTimeHours - effectiveTzHours;

    int Y = dt.year;
    int M = dt.month;
    double D = (double)dt.day + (utcTimeHours / 24.0);

    // Adjust month & year for Julian Day calculation
    if (M <= 2) {
        Y -= 1;
        M += 12;
    }

    // Gregorian calendar leap year correction
    int A = Y / 100;
    int B = 2 - A + (A / 4);

    // Julian Day (JD)
    double JD = floor(365.25 * (Y + 4716)) + floor(30.6001 * (M + 1)) + D + B - 1524.5;

    // Julian Century from J2000.0 epoch
    double T = (JD - 2451545.0) / 36525.0;

    // Geometric Mean Longitude of Sun (degrees)
    double L0 = 280.46646 + T * (36000.76983 + 0.0003032 * T);
    L0 = normalizeDegrees(L0);

    // Mean Anomaly of Sun (degrees)
    double M_sun = 357.52911 + T * (35999.05029 - 0.0001537 * T);
    M_sun = normalizeDegrees(M_sun);
    double M_sun_rad = toRadians(M_sun);

    // Sun's Equation of the Center
    double C = sin(M_sun_rad) * (1.914602 - T * (0.004817 + 0.000014 * T))
             + sin(2.0 * M_sun_rad) * (0.019993 - 0.000101 * T)
             + sin(3.0 * M_sun_rad) * 0.000289;

    // Sun's True Longitude
    double sunTrueLong = L0 + C;

    // Mean Obliquity of the Ecliptic (degrees)
    double eps0 = 23.439291 - T * (0.0130042 + 0.00000016 * T);
    double omega = 125.04 - 1934.136 * T;
    double eps = eps0 + 0.00256 * cos(toRadians(omega));

    // Sun's Apparent Longitude
    double lambda = sunTrueLong - 0.00569 - 0.00478 * sin(toRadians(omega));

    // Sun's Declination (delta)
    double sinDelta = sin(toRadians(eps)) * sin(toRadians(lambda));
    double delta = asin(sinDelta); // radians

    // Eccentricity of Earth's orbit
    double e = 0.016708634 - T * (0.000042037 + 0.0000001267 * T);

    // Equation of Time (EoT) in minutes
    double y = tan(toRadians(eps) / 2.0);
    y *= y;
    double L0_rad = toRadians(L0);
    double EoT = 4.0 * toDegrees(
        y * sin(2.0 * L0_rad)
        - 2.0 * e * sin(M_sun_rad)
        + 4.0 * e * y * sin(M_sun_rad) * cos(2.0 * L0_rad)
        - 0.5 * y * y * sin(4.0 * L0_rad)
        - 1.25 * e * e * sin(2.0 * M_sun_rad)
    );

    // True Solar Time (TST in minutes)
    double timeOffsetMin = EoT + 4.0 * (double)m_longitudeDeg - 60.0 * effectiveTzHours;
    double trueSolarTimeMin = (double)dt.hour * 60.0 + (double)dt.minute + ((double)dt.second / 60.0) + timeOffsetMin;
    trueSolarTimeMin = fmod(trueSolarTimeMin, 1440.0);
    if (trueSolarTimeMin < 0.0) trueSolarTimeMin += 1440.0;

    // Solar Hour Angle (H in degrees)
    double H = (trueSolarTimeMin / 4.0) - 180.0;
    if (H < -180.0) H += 360.0;
    double H_rad = toRadians(H);

    // Latitude in radians
    double phi_rad = toRadians(m_latitudeDeg);

    // Solar Zenith Angle (theta_z)
    double cosThetaZ = sin(phi_rad) * sin(delta) + cos(phi_rad) * cos(delta) * cos(H_rad);
    if (cosThetaZ > 1.0) cosThetaZ = 1.0;
    if (cosThetaZ < -1.0) cosThetaZ = -1.0;

    double thetaZ_rad = acos(cosThetaZ);
    double zenithDeg = toDegrees(thetaZ_rad);
    double elevationDeg = 90.0 - zenithDeg;

    // Atmospheric refraction correction for apparent elevation
    if (elevationDeg > -0.833) {
        double refr = 0.0;
        if (elevationDeg > 5.0) {
            refr = 58.1 / tan(toRadians(elevationDeg))
                 - 0.07 / pow(tan(toRadians(elevationDeg)), 3)
                 + 0.000086 / pow(tan(toRadians(elevationDeg)), 5);
        } else if (elevationDeg > -0.575) {
            refr = 1735.0 + elevationDeg * (-518.2 + elevationDeg * (103.4 + elevationDeg * (-12.79 + elevationDeg * 0.711)));
        } else {
            refr = -20.772 / tan(toRadians(elevationDeg));
        }
        elevationDeg += (refr / 3600.0);
        zenithDeg = 90.0 - elevationDeg;
    }

    // Solar Azimuth Angle (gamma_s in degrees clockwise from North: North = 0, East = 90, South = 180, West = 270)
    double sinThetaZ = sin(thetaZ_rad);
    double azimuthDeg = 180.0; // default at exact zenith

    if (fabs(sinThetaZ) > 1e-6) {
        double cosGamma = (sin(delta) - sin(phi_rad) * cos(thetaZ_rad)) / (cos(phi_rad) * sinThetaZ);
        if (cosGamma > 1.0) cosGamma = 1.0;
        if (cosGamma < -1.0) cosGamma = -1.0;

        double gamma = toDegrees(acos(cosGamma));
        // If hour angle is positive (afternoon), sun is west (azimuth > 180)
        if (H > 0.0) {
            azimuthDeg = 360.0 - gamma;
        } else {
            azimuthDeg = gamma;
        }
    }

    pos.azimuthDeg   = (float)normalizeDegrees(azimuthDeg);
    pos.elevationDeg = (float)elevationDeg;
    pos.zenithDeg    = (float)zenithDeg;
    pos.isSunAboveHorizon = isSunUp(pos.elevationDeg);
    pos.isValid      = true;

    return pos;
}
