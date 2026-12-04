#pragma once

#include <Arduino.h>
#include <Wire.h>
#include "Config.h"
#include "Types.h"
#include <Arduino_APDS9960.h>
#define HAS_ARDUINO_APDS9960 1

/**
 * @brief Optical Sensing Subsystem
 * Integrates APDS9960 Ambient Light/Color sensor, with modular extensible support
 * for 1-3 UV sensors (LTR390/AS7331) and 3-photodiode differential tracking arrays.
 */
class LightModule {
public:
    enum OpticalSource : uint8_t {
        OPTICAL_SOURCE_APDS9960_ONLY = 0,
        OPTICAL_SOURCE_WITH_PHOTODIODES,
        OPTICAL_SOURCE_WITH_UV_LTR390
    };

    LightModule();

    /**
     * @brief Initializes APDS9960 and any attached auxiliary optical sensors
     * @param source Configures active optical sensor set
     * @return true if primary light sensor responds
     */
    bool begin(OpticalSource source = OPTICAL_SOURCE_APDS9960_ONLY);

    /**
     * @brief Periodic non-blocking read of ambient lux, color, UV, and differential light gradients
     * @param outReading Populated OpticalReading structure
     * @return true if read was successful
     */
    bool update(OpticalReading &outReading);

    /** @brief Power the APDS9960 down before MCU sleep (Phase 9) */
    void sleep();

    /** @brief Re-initialize the APDS9960 after sleep() */
    bool wake();
    /**
     * @brief Optional filter hook: allows inserting custom filtering algorithm on light readings
     */
    typedef void (*FilterHook)(float rawLux, float rawDiffAz, float rawDiffEl,
                               float &filtLux, float &filtDiffAz, float &filtDiffEl);
    void setFilterHook(FilterHook hook) { m_filterHook = hook; }

    void setSource(OpticalSource source) { m_source = source; }
    OpticalSource getSource() const { return m_source; }

private:
    OpticalSource m_source;
    bool          m_apdsInitialized;
    bool          m_uvInitialized;
    FilterHook    m_filterHook;
    uint16_t      m_lastR;
    uint16_t      m_lastG;
    uint16_t      m_lastB;
    uint16_t      m_lastC;
    float         m_lastLux;
    bool          m_hasValidRgbc;

    bool initAPDS9960();
    bool initLTR390();
    float readLTR390UvIndex();
    void readPhotodiodeArray(float &diffAzimuth, float &diffElevation, float &derivedLux);
};

extern LightModule g_lightModule;
