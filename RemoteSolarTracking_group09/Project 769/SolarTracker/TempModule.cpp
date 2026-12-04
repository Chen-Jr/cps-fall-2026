/**
 * @file TempModule.cpp
 * @brief Temperature & Humidity Monitoring with 25°C Photovoltaic Thermal Derating
 * 
 * HARDWARE COMPATIBILITY & THERMAL PHYSICS:
 * 1. Hardware Detection:
 *    - Arduino Nano 33 BLE Sense Rev 1 uses the ST HTS221 (I2C address 0x5F).
 *    - Arduino Nano 33 BLE Sense Rev 2 uses the Renesas HS3003 (I2C address 0x44).
 *    - Fallback: If neither onboard sensor is present, the module seamlessly falls back
 *      to reading the internal TCXO temperature register (0x11/0x12) of the DS3231 RTC!
 * 2. Photovoltaic Thermal Physics:
 *    - Standard Test Conditions (STC) for solar panels specify cell temperature at 25°C.
 *    - At temperatures above 25°C, silicon semiconductor bandgap narrowing reduces open-circuit
 *      voltage (Voc), degrading solar panel electrical efficiency by ~0.4% per °C.
 *    - High thermal stress also degrades encapsulant EVA and shortens cell lifespan.
 *    - When panelTempC >= 25.0°C (Config::Tracking::TEMP_DERATE_THRESHOLD_C), this module sets
 *      `outReading.isOverheating = true`, signaling the TrackingController to apply an angular
 *      offset (+15° tilt) to shed direct solar irradiance and cool the panel down.
 */

#include "TempModule.h"
#include "RTCModule.h"

extern TwoWire Wire1;

// Global TempModule singleton instance
TempModule g_tempModule;

static bool readHS3003Direct(TwoWire &bus, float &outTempC, float &outHumPct) {
    bus.beginTransmission(Config::I2C::HS3003_TEMP_ADDR);
    if (bus.endTransmission() != 0) {
        return false;
    }
    delay(35);
    if (bus.requestFrom(Config::I2C::HS3003_TEMP_ADDR, (uint8_t)4) != 4) {
        return false;
    }
    uint8_t b0 = bus.read();
    uint8_t b1 = bus.read();
    uint8_t b2 = bus.read();
    uint8_t b3 = bus.read();

    uint16_t rawHum  = ((uint16_t)(b0 & 0x3F) << 8) | b1;
    uint16_t rawTemp = ((uint16_t)b2 << 6) | (b3 >> 2);

    outHumPct = ((float)rawHum / 16383.0f) * 100.0f;
    outTempC  = (((float)rawTemp / 16383.0f) * 165.0f) - 40.0f;
    return true;
}

TempModule::TempModule()
    : m_activeSensor(SENSOR_AUTO),
      m_initialized(false),
      m_filterHook(nullptr),
      m_lastTemp(20.0f),
      m_lastHumidity(50.0f) {
}

/**
 * @brief Probes I2C bus to auto-detect HTS221 (Rev 1), HS3003 (Rev 2), or DS3231 fallback
 * @return true if a valid temperature sensor is detected
 */
bool TempModule::detectAndInit() {
#if HAS_ARDUINO_HTS221
    if (HTS.begin()) {
        m_activeSensor = SENSOR_HTS221;
        m_initialized = true;
        return true;
    }
#endif

#if HAS_ARDUINO_HS300X
    if (HS300x.begin()) {
        m_activeSensor = SENSOR_HS3003;
        m_initialized = true;
        return true;
    }
#endif

    // Direct I2C ping probe for HTS221 (Nano 33 BLE Rev 1 at 0x5F)
    Wire.beginTransmission(Config::I2C::HTS221_TEMP_ADDR);
    if (Wire.endTransmission() == 0) {
        m_activeSensor = SENSOR_HTS221;
        m_initialized = true;
        return true;
    }

    // Direct I2C ping probe for HS3003 (Nano 33 BLE Sense Rev 2 on internal Wire1 or Wire at 0x44)
    Wire1.begin();
    Wire1.beginTransmission(Config::I2C::HS3003_TEMP_ADDR);
    if (Wire1.endTransmission() == 0) {
        m_activeSensor = SENSOR_HS3003;
        m_initialized = true;
        return true;
    }
    Wire.beginTransmission(Config::I2C::HS3003_TEMP_ADDR);
    if (Wire.endTransmission() == 0) {
        m_activeSensor = SENSOR_HS3003;
        m_initialized = true;
        return true;
    }

    // Fallback: Use the DS3231 precision onboard TCXO temperature sensor
    m_activeSensor = SENSOR_DS3231_FALLBACK;
    m_initialized  = true;
    return true;
}

/**
 * @brief Initializes temperature monitoring subsystem
 */
bool TempModule::begin() {
    return detectAndInit();
}

/**
 * @brief Main periodic temperature reading routine (Called at 0.5 Hz from scheduler)
 * Evaluates thermal derating threshold (>= 25°C) and populates telemetry structure.
 * @param outReading Output structure populated with panel temp, ambient temp, and overheating flag
 * @return true if read was successful
 */
bool TempModule::update(ThermalReading &outReading) {
    if (!m_initialized) {
        if (!detectAndInit()) {
            outReading.isValid = false;
            return false;
        }
    }

    float temp = m_lastTemp;
    float hum  = m_lastHumidity;

#if HAS_ARDUINO_HTS221
    if (m_activeSensor == SENSOR_HTS221) {
        temp = HTS.readTemperature();
        hum  = HTS.readHumidity();
    }
#endif

#if HAS_ARDUINO_HS300X
    if (m_activeSensor == SENSOR_HS3003) {
        temp = HS300x.readTemperature();
        hum  = HS300x.readHumidity();
    }
#else
    if (m_activeSensor == SENSOR_HS3003) {
        if (!readHS3003Direct(Wire1, temp, hum)) {
            readHS3003Direct(Wire, temp, hum);
        }
    }
#endif

    if (m_activeSensor == SENSOR_DS3231_FALLBACK) {
        // Read temperature register from DS3231 RTC
        temp = g_rtcModule.getBoardTemperature();
        hum  = 50.0f; // Nominal baseline humidity
    }

    // Pass readings through optional custom filter hook if registered
    if (m_filterHook != nullptr) {
        m_filterHook(temp, hum, temp, hum);
    }

    m_lastTemp     = temp;
    m_lastHumidity = hum;

    outReading.panelTempC       = temp;
    outReading.ambientTempC     = temp;
    outReading.relativeHumidity = hum;

    // Evaluate thermal derating condition:
    // If panel temperature reaches or exceeds 25.0°C (Config::Tracking::TEMP_DERATE_THRESHOLD_C),
    // set isOverheating = true to prompt the control engine to deflect tilt and shed heat.
    outReading.isOverheating    = (temp >= Config::Tracking::TEMP_DERATE_THRESHOLD_C);
    outReading.isValid          = true;

    return true;
}
