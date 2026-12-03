#pragma once

#include <Arduino.h>
#include <Wire.h>
#include "Config.h"
#include "Types.h"
#include <Adafruit_AS7343.h>
#define HAS_ADAFRUIT_AS7343 1

/**
 * @brief AS7343 14-channel spectral sensor driver (Adafruit breakout, I2C 0x39)
 *
 * Reads all 14 channels (F1-F8, FZ, FY, FXL, NIR and two clear/VIS channels) as RAW ADC
 * counts. No analysis is performed yet - the raw data is for logging over BLE and for a
 * possible future ML model that tells full sun from shade/cloud.
 *
 * Requires the "Adafruit AS7343" library (and its Adafruit BusIO dependency).
 *
 * NOTE: the Adafruit library reads a frame in 18-channel auto-SMUX mode (3 cycles), which
 * takes ~150 ms at the default integration time and is BLOCKING. The main sketch only
 * requests a frame when the servos are not moving to avoid disturbing motion smoothing.
 *
 * Auto-ranging: direct sun and shade differ by orders of magnitude, so gain is stepped
 * down when a frame saturates and up when the signal is very weak. The gain used is
 * stored in each reading so counts can be normalised later.
 */
class SpectralModule {
public:
    SpectralModule();

    /**
     * @brief Initialize the AS7343 with integration time / gain from Config
     * @param wireInstance TwoWire bus (default: Wire)
     * @return true if the sensor was found and configured
     */
    bool begin(TwoWire &wireInstance = Wire);

    /**
     * @brief Read one full 14-channel frame (blocking ~150 ms) and auto-range the gain
     * @param outReading Populated SpectralReading
     * @return true if the frame was read successfully
     */
    bool update(SpectralReading &outReading);

    /** @brief Power the sensor down before MCU sleep */
    bool sleep();

    /** @brief Power the sensor back up after sleep() */
    bool wake();

    bool isOnline() const { return m_online; }

private:
    bool     m_online;
    uint8_t  m_gainIndex;   // Current gain code (Adafruit enum value)
    TwoWire* m_wire;

#if HAS_ADAFRUIT_AS7343
    Adafruit_AS7343 m_sensor;
#endif

    void setFlickerGain(uint8_t gainIdx);
    void measureFlicker(uint16_t &outFlickerHz, uint8_t &outRawStatus);
    void applyAutoGain(uint16_t peakCounts, bool saturated);
};

extern SpectralModule g_spectralModule;
