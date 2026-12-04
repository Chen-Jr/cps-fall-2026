#pragma once

#include <Arduino.h>
#include "Config.h"
#include "Types.h"

/**
 * @brief 18650 battery monitor for the Adafruit BQ25185 board
 *
 * The BQ25185 board is only confirmed to expose status LEDs and a BAT pin (no status
 * GPIO assumed). So:
 *  - Battery voltage is measured from the BAT pin through a 100k/100k divider into an ADC pin.
 *  - Charging is INFERRED: panel power (from the INA260) above a minimum AND battery not full.
 *    This is a heuristic - it can be wrong when the charger is in thermal regulation
 *    or the battery is nearly full and tapering.
 */
class BatteryMonitor {
public:
    BatteryMonitor();

    /**
     * @brief Configure the ADC for battery sensing
     * @param pin Analog pin connected to the divider (default from Config)
     * @return true when configured
     */
    bool begin(uint8_t pin = Config::Pins::BATTERY_VOLT_PIN);

    /**
     * @brief Sample battery voltage (averaged) and evaluate thresholds
     * @param outReading Populated BatteryReading
     * @param panelPowerMW Latest panel power from INA260 in mW (use 0 if unavailable)
     * @return true if the reading is plausible (inside 0 - 5 V)
     */
    bool update(BatteryReading &outReading, float panelPowerMW = 0.0f);

private:
    uint8_t m_pin;
    bool    m_initialized;
};

extern BatteryMonitor g_batteryMonitor;
