/**
 * @file LightModule.cpp
 * @brief Optical Sensing Subsystem (APDS9960, LTR390 UV & Photodiode Array)
 * 
 * OPTICAL SENSING ARCHITECTURE:
 * 1. Primary Sensor (APDS9960):
 *    - Onboard sensor on Nano 33 BLE Sense (I2C address 0x39).
 *    - Measures Red, Green, Blue, and Clear (RGBC) photodiode channels.
 *    - Clear channel count is converted to approximate ambient lux (lux = clear * 1.25).
 * 2. Optional UV Sensor (LTR390):
 *    - Communicates over I2C (address 0x53).
 *    - Reads 18-bit ultraviolet radiation counts and converts to standard UV Index.
 * 3. Optional 3-Photodiode Quadrant Array:
 *    - Connected to analog pins A0 (East), A1 (West), and A2 (Top).
 *    - Differential Math:
 *      * diffAzimuth   = (East - West) / (East + West)
 *      * diffElevation = (Top - Avg(East, West)) / (Top + Avg(East, West))
 *    - Produces a normalized gradient [-1.0 to +1.0] used by the tracking controller
 *      for fine-tuning panel alignment directly towards the brightest light source.
 */

#include "LightModule.h"

// Global LightModule singleton instance
LightModule g_lightModule;

LightModule::LightModule()
    : m_source(OPTICAL_SOURCE_APDS9960_ONLY),
      m_apdsInitialized(false),
      m_uvInitialized(false),
      m_filterHook(nullptr),
      m_lastR(0),
      m_lastG(0),
      m_lastB(0),
      m_lastC(0),
      m_lastLux(0.0f),
      m_hasValidRgbc(false) {
}

/**
 * @brief Initializes primary optical sensor and any selected auxiliary sensors
 * @param source Specifies active optical sensor configuration
 * @return true if primary sensor responded
 */
bool LightModule::begin(OpticalSource source) {
    m_source = source;
    m_apdsInitialized = initAPDS9960();

    if (m_source == OPTICAL_SOURCE_WITH_UV_LTR390) {
        m_uvInitialized = initLTR390();
    } else if (m_source == OPTICAL_SOURCE_WITH_PHOTODIODES) {
        // Configure analog input pins for external photodiode array
        pinMode(Config::Pins::PHOTODIODE_EAST_PIN, INPUT);
        pinMode(Config::Pins::PHOTODIODE_WEST_PIN, INPUT);
        pinMode(Config::Pins::PHOTODIODE_TOP_PIN, INPUT);
    }

    return m_apdsInitialized;
}

/**
 * @brief Hardware initialization of onboard APDS9960 light/color sensor
 */
bool LightModule::initAPDS9960() {
#if HAS_ARDUINO_APDS9960
    if (APDS.begin()) {
        return true;
    }
#endif
    // Fallback I2C verification for APDS9960 at address 0x39
    Wire.beginTransmission(Config::I2C::APDS9960_ADDR);
    return (Wire.endTransmission() == 0);
}

/**
 * @brief Powers the APDS9960 down for MCU sleep (Phase 9)
 */
void LightModule::sleep() {
#if HAS_ARDUINO_APDS9960
    if (m_apdsInitialized) {
        APDS.end();
    }
#endif
    m_apdsInitialized = false;
}

/**
 * @brief Re-initializes the APDS9960 after sleep()
 */
bool LightModule::wake() {
    m_apdsInitialized = initAPDS9960();
    return m_apdsInitialized;
}

/**
 * @brief Hardware initialization of optional LTR390 UV sensor over I2C
 */
bool LightModule::initLTR390() {
    Wire.beginTransmission(Config::I2C::LTR390_UV_ADDR);
    if (Wire.endTransmission() != 0) {
        return false;
    }

    // Configure LTR390 for UVS mode (Main Control register 0x00: bit 3 = UVS mode, bit 1 = Active)
    Wire.beginTransmission(Config::I2C::LTR390_UV_ADDR);
    Wire.write(0x00); // MAIN_CTRL register
    Wire.write(0x0A); // UVS mode active
    return (Wire.endTransmission() == 0);
}

/**
 * @brief Reads raw UV counts from LTR390 registers and calculates standard UV Index
 * @return UV Index value (0.0 to 12.0+)
 */
float LightModule::readLTR390UvIndex() {
    if (!m_uvInitialized) return 0.0f;

    // Point to ALS/UVS data register 0 (0x0D)
    Wire.beginTransmission(Config::I2C::LTR390_UV_ADDR);
    Wire.write(0x0D);
    if (Wire.endTransmission() != 0) return 0.0f;

    // Read 3 consecutive bytes (18-bit UV data)
    if (Wire.requestFrom(Config::I2C::LTR390_UV_ADDR, (uint8_t)3) != 3) {
        return 0.0f;
    }

    uint32_t data0  = Wire.read();
    uint32_t data1  = Wire.read();
    uint32_t data2  = Wire.read() & 0x0F;
    uint32_t rawUVS = data0 | (data1 << 8) | (data2 << 16);

    // Standard LTR390 UV sensitivity factor (at default 18-bit resolution & 18x gain)
    return (float)rawUVS / 2300.0f;
}

/**
 * @brief Computes normalized differential optical gradients from 3 analog photodiodes
 * @param diffAzimuth Output horizontal gradient: -1.0 (West dominant) to +1.0 (East dominant)
 * @param diffElevation Output vertical gradient: -1.0 (Bottom dominant) to +1.0 (Top dominant)
 * @param derivedLux Overall ambient light estimate from total photodiode response
 */
void LightModule::readPhotodiodeArray(float &diffAzimuth, float &diffElevation, float &derivedLux) {
    int rawEast = analogRead(Config::Pins::PHOTODIODE_EAST_PIN);
    int rawWest = analogRead(Config::Pins::PHOTODIODE_WEST_PIN);
    int rawTop  = analogRead(Config::Pins::PHOTODIODE_TOP_PIN);

    // Differential Azimuth: (East - West) / (East + West + epsilon)
    float sumHoriz = (float)(rawEast + rawWest) + 1.0f; // +1.0 prevents division by zero in darkness
    diffAzimuth    = (float)(rawEast - rawWest) / sumHoriz;

    // Differential Elevation: (Top - Average(East, West)) / Total
    float avgHoriz = sumHoriz / 2.0f;
    float sumVert  = (float)rawTop + avgHoriz + 1.0f;
    diffElevation  = (float)(rawTop - avgHoriz) / sumVert;

    // Derived lux estimate
    derivedLux = (float)(rawEast + rawWest + rawTop) * 0.5f;
}

/**
 * @brief Main periodic read routine (Called at 5 Hz from scheduler)
 * @param outReading Output structure populated with lux, raw colors, UV, and differential trim
 * @return true if read was successful
 */
bool LightModule::update(OpticalReading &outReading) {
    float lux = m_lastLux;
    int r = (int)m_lastR, g = (int)m_lastG, b = (int)m_lastB, c = (int)m_lastC;
    float diffAz = 0.0f;
    float diffEl = 0.0f;
    float uv     = 0.0f;

#if HAS_ARDUINO_APDS9960
    if (!m_apdsInitialized) {
        m_apdsInitialized = APDS.begin();
    }
    // Sample onboard APDS9960 RGBC color channels when ready; keep previous valid reading between cycles
    if (m_apdsInitialized && APDS.colorAvailable()) {
        int nr = 0, ng = 0, nb = 0, nc = 0;
        APDS.readColor(nr, ng, nb, nc);
        r = nr; g = ng; b = nb; c = nc;
        // CIE photopic illuminance approximation matching DataCollector_Sketch
        lux = (0.3296f * (float)r) + (1.0763f * (float)g) - (0.1932f * (float)b);
        if (lux < 0.0f) lux = (float)c * 0.8f;
        m_lastR = (uint16_t)r;
        m_lastG = (uint16_t)g;
        m_lastB = (uint16_t)b;
        m_lastC = (uint16_t)c;
        m_lastLux = lux;
        m_hasValidRgbc = true;
    }
#endif

    // Process auxiliary optical sensors
    if (m_source == OPTICAL_SOURCE_WITH_PHOTODIODES) {
        float pdLux = 0.0f;
        readPhotodiodeArray(diffAz, diffEl, pdLux);
        if (lux == 0.0f) {
            lux = pdLux; // Use photodiode lux if APDS9960 not populated
        }
    } else if (m_source == OPTICAL_SOURCE_WITH_UV_LTR390) {
        uv = readLTR390UvIndex();
    }

    // Pass readings through optional custom filter hook if attached
    if (m_filterHook != nullptr) {
        m_filterHook(lux, diffAz, diffEl, lux, diffAz, diffEl);
    }

    // Populate telemetry structure
    outReading.ambientLux    = lux;
    outReading.rawClear      = (uint16_t)c;
    outReading.rawRed        = (uint16_t)r;
    outReading.rawGreen      = (uint16_t)g;
    outReading.rawBlue       = (uint16_t)b;
    outReading.uvIndex       = uv;
    outReading.diffAzimuth   = diffAz;
    outReading.diffElevation = diffEl;
    // Set sunny flag if lux exceeds configured threshold (Config::Tracking::MIN_SUNNY_LUX)
    outReading.isSunny       = (lux >= Config::Tracking::MIN_SUNNY_LUX);
    outReading.isValid       = (m_apdsInitialized || m_source == OPTICAL_SOURCE_WITH_PHOTODIODES);

    return outReading.isValid;
}
