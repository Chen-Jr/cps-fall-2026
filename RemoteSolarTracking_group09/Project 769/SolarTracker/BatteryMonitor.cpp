#include "BatteryMonitor.h"

BatteryMonitor g_batteryMonitor;

BatteryMonitor::BatteryMonitor()
    : m_pin(Config::Pins::BATTERY_VOLT_PIN), m_initialized(false) {
}

bool BatteryMonitor::begin(uint8_t pin) {
    m_pin = pin;
    pinMode(m_pin, INPUT);
    analogReadResolution(Config::Power::ADC_RESOLUTION_BITS);
    m_initialized = true;
    return true;
}

bool BatteryMonitor::update(BatteryReading &outReading, float panelPowerMW) {
    if (!m_initialized) {
        outReading.isValid = false;
        return false;
    }

    // Average several samples to reduce ADC noise (battery voltage changes very slowly)
    uint32_t sum = 0;
    for (uint8_t i = 0; i < Config::Power::ADC_SAMPLES_AVERAGED; i++) {
        sum += analogRead(m_pin);
    }
    float raw     = (float)sum / (float)Config::Power::ADC_SAMPLES_AVERAGED;
    float maxCode = (float)((1UL << Config::Power::ADC_RESOLUTION_BITS) - 1);

    // ADC code -> pin voltage -> battery voltage (undo the resistor divider)
    float pinVolts     = (raw / maxCode) * Config::Power::ADC_REFERENCE_V;
    float batteryVolts = pinVolts * Config::Power::BATTERY_DIVIDER_RATIO;

    outReading.voltageV = batteryVolts;

    // Plausibility: a 1S Li-ion should be roughly 2.5 - 4.5 V; far outside = wiring fault
    outReading.isValid = (batteryVolts > 2.0f && batteryVolts < 5.0f);

    outReading.isLow      = outReading.isValid && (batteryVolts < Config::Power::BATTERY_LOW_V);
    outReading.isCritical = outReading.isValid && (batteryVolts < Config::Power::BATTERY_CRITICAL_V);

    // Heuristic charge inference (see class comment)
    outReading.isChargingInferred = outReading.isValid &&
                                    (panelPowerMW >= Config::Power::CHARGE_MIN_PANEL_MW) &&
                                    (batteryVolts < Config::Power::BATTERY_FULL_V);

    return outReading.isValid;
}
