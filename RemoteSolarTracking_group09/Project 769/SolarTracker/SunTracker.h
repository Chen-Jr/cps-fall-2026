#pragma once

#include <Arduino.h>
#include "Config.h"
#include "Types.h"

/**
 * @brief Astronomical Solar Position Calculator (PSA / NOAA Ephemeris Algorithm)
 * Computes topocentric solar azimuth and elevation without needing internet or GPS.
 */
class SunTracker {
public:
    SunTracker();

    /**
     * @brief Configure geographic location and timezone
     * @param latitudeDeg North latitude in decimal degrees (-90 to +90)
     * @param longitudeDeg East longitude in decimal degrees (-180 to +180, West is negative)
     * @param timezoneHours UTC offset in decimal hours (e.g. -5.0 for EST, -4.0 for EDT)
     */
    void setLocation(float latitudeDeg, float longitudeDeg, float timezoneHours);

    /**
     * @brief Calculate topocentric solar azimuth and elevation for given date/time
     * @param dt Validated local date and time from DS3231 RTC
     * @return SolarPosition populated with Azimuth, Elevation, Zenith, and Day/Night flag
     */
    SolarPosition calculate(const SystemDateTime &dt);

    /**
     * @brief Check if sun is sufficiently above horizon for tracking
     * @param elevationDeg Solar elevation in degrees
     * @return true if daytime
     */
    static bool isSunUp(float elevationDeg);

    float getLatitude() const { return m_latitudeDeg; }
    float getLongitude() const { return m_longitudeDeg; }
    float getTimezone() const { return m_timezoneHours; }

private:
    float m_latitudeDeg;
    float m_longitudeDeg;
    float m_timezoneHours;

    static double toRadians(double deg);
    static double toDegrees(double rad);
    static double normalizeDegrees(double deg);
};

extern SunTracker g_sunTracker;
