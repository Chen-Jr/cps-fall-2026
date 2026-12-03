#include "SpectralModule.h"

SpectralModule g_spectralModule;

// Position of each logical channel inside the Adafruit library's 18-value buffer.
// (18-channel auto-SMUX order: cycle 1 = FZ, FY, FXL, NIR, VIS, VIS; cycle 2 = F2, F3, F4, F6,
//  VIS, VIS; cycle 3 = F1, F7, F8, F5, VIS, VIS.) The clear (VIS) channel is repeated in every
// cycle; only the first cycle's pair is kept to give the 14 distinct channels.
#if HAS_ADAFRUIT_AS7343
static const uint8_t SPECTRAL_BUFFER_INDEX[SPEC_CHANNEL_COUNT] = {
    12, // SPEC_F1_405NM
    6,  // SPEC_F2_425NM
    7,  // SPEC_F3_475NM
    8,  // SPEC_F4_515NM
    15, // SPEC_F5_550NM
    9,  // SPEC_F6_640NM
    13, // SPEC_F7_690NM
    14, // SPEC_F8_745NM
    0,  // SPEC_FZ_450NM
    1,  // SPEC_FY_555NM
    2,  // SPEC_FXL_600NM
    3,  // SPEC_NIR_855NM
    4,  // SPEC_CLEAR_A
    5   // SPEC_CLEAR_B
};
#endif

SpectralModule::SpectralModule()
    : m_online(false), m_gainIndex(Config::Spectral::GAIN_START_INDEX), m_wire(&Wire) {
}

void SpectralModule::setFlickerGain(uint8_t gainIdx) {
#if HAS_ADAFRUIT_AS7343
    if (m_wire == nullptr) return;
    if (gainIdx > (uint8_t)AS7343_GAIN_2048X) {
        gainIdx = (uint8_t)AS7343_GAIN_2048X;
    }
    // Register FD_TIME_2 (0xE2): bits [7:3] = FD_GAIN, bits [2:0] = FD_TIME MSB (default 0x01)
    m_wire->beginTransmission(Config::I2C::AS7343_ADDR);
    m_wire->write(AS7343_FD_TIME_2);
    m_wire->write((uint8_t)((gainIdx << 3) | 0x01));
    m_wire->endTransmission();
#else
    (void)gainIdx;
#endif
}

void SpectralModule::measureFlicker(uint16_t &outFlickerHz, uint8_t &outRawStatus) {
    outFlickerHz = 0;
    outRawStatus = 0;
#if HAS_ADAFRUIT_AS7343
    if (!m_online || m_wire == nullptr) return;

    uint8_t fdGain = m_gainIndex;
    for (uint8_t attempt = 0; attempt < 3; attempt++) {
        setFlickerGain(fdGain);

        // Clear sticky FD_STATUS bits by writing 0x3C to register 0xE3
        m_wire->beginTransmission(Config::I2C::AS7343_ADDR);
        m_wire->write(AS7343_FD_STATUS);
        m_wire->write(0x3C);
        m_wire->endTransmission();

        // Enable Flicker Detection engine (FDEN bit 6 in ENABLE register)
        m_sensor.enableFlickerDetection(true);

        // Wait up to 200 ms for FD_MEASUREMENT_VALID (bit 5 = 0x20) or FD_SATURATION (bit 4 = 0x10)
        uint32_t t0 = millis();
        uint8_t status = 0;
        while (millis() - t0 < 200) {
            status = m_sensor.getFlickerStatus();
            if (status & 0x30) break; // Valid (0x20) or Saturated (0x10)
            delay(2);
        }
        outRawStatus = status;

        // If FD_SATURATION_DETECTED (bit 4 = 0x10) and we can lower gain, step down and retry
        if ((status & 0x10) && fdGain > 0) {
            m_sensor.enableFlickerDetection(false);
            fdGain = (fdGain >= 2) ? (fdGain - 2) : 0;
            continue;
        }
        break;
    }

    outFlickerHz = (uint16_t)m_sensor.getFlickerFrequency();
    m_sensor.enableFlickerDetection(false);
#endif
}

bool SpectralModule::begin(TwoWire &wireInstance) {
    m_online = false;
    m_wire   = &wireInstance;

#if HAS_ADAFRUIT_AS7343
    // Adafruit begin() performs a software reset and takes a few hundred ms (startup only)
    if (!m_sensor.begin(Config::I2C::AS7343_ADDR, &wireInstance)) {
        return false;
    }

    m_sensor.setATIME(Config::Spectral::ATIME);
    m_sensor.setASTEP(Config::Spectral::ASTEP);
    m_sensor.setSMUXMode(AS7343_SMUX_18CH);              // All channels in one frame
    m_gainIndex = Config::Spectral::GAIN_START_INDEX;
    m_sensor.setGain((as7343_gain_t)m_gainIndex);
    setFlickerGain(m_gainIndex);                         // Sync FD_GAIN (starts at 2x instead of 256x)
    m_sensor.enableLED(false);                           // Passive sensing: keep the onboard LED off

    m_online = true;
    return true;
#else
    return false; // Library not installed
#endif
}

/**
 * @brief Adjust gain for the next frame based on this frame's result
 * - Saturated: halve gain (one step) so bright sun does not clip
 * - Very weak signal: double gain (one step) to keep resolution in shade
 */
void SpectralModule::applyAutoGain(uint16_t peakCounts, bool saturated) {
#if HAS_ADAFRUIT_AS7343
    uint8_t newGain = m_gainIndex;

    if ((saturated || peakCounts >= Config::Spectral::HIGH_SIGNAL_COUNTS) &&
        m_gainIndex > Config::Spectral::GAIN_MIN_INDEX) {
        if (peakCounts >= Config::Spectral::FULL_SCALE_COUNTS &&
            m_gainIndex >= (uint8_t)(Config::Spectral::GAIN_MIN_INDEX + 2)) {
            newGain = m_gainIndex - 2; // Fast 4x step-down when clipped at 18000 ceiling
        } else {
            newGain = m_gainIndex - 1;
        }
    } else if (!saturated && peakCounts < Config::Spectral::LOW_SIGNAL_COUNTS &&
               m_gainIndex < Config::Spectral::GAIN_MAX_INDEX) {
        newGain = m_gainIndex + 1;
    }

    if (newGain != m_gainIndex) {
        m_gainIndex = newGain;
        m_sensor.setGain((as7343_gain_t)m_gainIndex);
    }
#else
    (void)peakCounts;
    (void)saturated;
#endif
}

bool SpectralModule::update(SpectralReading &outReading) {
#if HAS_ADAFRUIT_AS7343
    if (!m_online) {
        outReading.isValid = false;
        return false;
    }

    uint16_t buffer[18] = {0};
    if (!m_sensor.readAllChannels(buffer)) {
        outReading.isValid = false;
        return false;
    }

    // Reorder the library's 18-value buffer into our 14 logical channels
    uint16_t peak = 0;
    for (uint8_t i = 0; i < SPEC_CHANNEL_COUNT; i++) {
        uint16_t v = buffer[SPECTRAL_BUFFER_INDEX[i]];
        outReading.channels[i] = v;
        if (v > peak) peak = v;
    }

    outReading.gainIndex   = m_gainIndex; // Gain that THIS frame was taken at
    outReading.isSaturated = m_sensor.isAnalogSaturated() || m_sensor.isDigitalSaturated() ||
                             (peak >= Config::Spectral::FULL_SCALE_COUNTS);
    measureFlicker(outReading.flickerHz, outReading.flickerStatus);
    outReading.isValid     = true;

    // Prepare gain for the NEXT frame
    applyAutoGain(peak, outReading.isSaturated);
    return true;
#else
    outReading.isValid = false;
    return false;
#endif
}

bool SpectralModule::sleep() {
#if HAS_ADAFRUIT_AS7343
    return m_online && m_sensor.powerOn(false);
#else
    return false;
#endif
}

bool SpectralModule::wake() {
#if HAS_ADAFRUIT_AS7343
    return m_online && m_sensor.powerOn(true);
#else
    return false;
#endif
}
