#pragma once

#include <Arduino.h>
#include <Wire.h>
#include "Config.h"
#include "Types.h"

#if __has_include(<Arduino_HTS221.h>)
    #include <Arduino_HTS221.h>
    #define HAS_ARDUINO_HTS221 1
#else
    #define HAS_ARDUINO_HTS221 0
#endif

#if __has_include(<Arduino_HS300x.h>)
    #include <Arduino_HS300x.h>
    #define HAS_ARDUINO_HS300X 1
#else
    #define HAS_ARDUINO_HS300X 0
#endif

/**
 * @brief Temperature & Humidity Subsystem (HTS221 Rev1 / HS3003 Rev2)
 * Monitors panel & ambient thermal state, sets flags for thermal derating (>= 25 C)
 * to adjust tracking angle and protect solar panel from heat degradation.
 */
class TempModule {
public:
    enum SensorType : uint8_t {
        SENSOR_AUTO = 0,
        SENSOR_HTS221,
        SENSOR_HS3003,
        SENSOR_DS3231_FALLBACK
    };

    TempModule();

    /**
     * @brief Initialize temperature sensor (auto-detects HTS221 vs HS3003 vs DS3231 fallback)
     * @return true if a valid temperature source was detected
     */
    bool begin();

    /**
     * @brief Periodic non-blocking read of temperature, humidity, and overheating evaluation
     * @param outReading Populated ThermalReading structure
     * @return true if read was successful
     */
    bool update(ThermalReading &outReading);

    /**
     * @brief Optional filter hook: allows inserting custom smoothing filter for temperature
     */
    typedef void (*FilterHook)(float rawTemp, float rawHum, float &filtTemp, float &filtHum);
    void setFilterHook(FilterHook hook) { m_filterHook = hook; }

    SensorType getActiveSensor() const { return m_activeSensor; }

private:
    SensorType m_activeSensor;
    bool       m_initialized;
    FilterHook m_filterHook;
    float      m_lastTemp;
    float      m_lastHumidity;

    bool detectAndInit();
};

extern TempModule g_tempModule;
