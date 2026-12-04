#pragma once

#include <Arduino.h>
#include <Wire.h>
#include "Config.h"
#include "Types.h"

/**
 * @brief INA260 panel power monitor driver (Adafruit INA260 breakout, I2C 0x40)
 *
 * The INA260 has an integrated 2 mOhm shunt, so it reports current, bus voltage and
 * power directly - no external calibration is needed. It is wired in the solar panel
 * line (between the panel and the BQ25185 charger input), so it measures what the
 * PANEL produces. Communicates directly over Wire without external library bloat.
 *
 * Resolution: voltage 1.25 mV/LSB, current 1.25 mA/LSB (signed), power 10 mW/LSB.
 */
class PowerModule {
public:
    PowerModule();

    /**
     * @brief Initialize INA260: verify chip ID and configure averaging / conversion times
     * @param wireInstance TwoWire bus (default: Wire)
     * @param address 7-bit I2C address (default from Config)
     * @return true if an INA260 responded with the correct manufacturer / die ID
     */
    bool begin(TwoWire &wireInstance = Wire, uint8_t address = Config::I2C::INA260_ADDR);

    /**
     * @brief Read panel bus voltage, current and power
     * @param outReading Populated PowerReading
     * @return true if the read succeeded
     */
    bool update(PowerReading &outReading);

    /**
     * @brief Put the INA260 into shutdown mode (about 2 uA) before MCU sleep
     * @return true on success
     */
    bool sleep();

    /**
     * @brief Resume continuous measurement after sleep()
     * @return true on success
     */
    bool wake();

    /** @brief True if begin() found the chip */
    bool isOnline() const { return m_online; }

private:
    TwoWire* m_wire;
    uint8_t  m_address;
    bool     m_online;

    bool readRegister(uint8_t reg, uint16_t &value);
    bool writeRegister(uint8_t reg, uint16_t value);
};

extern PowerModule g_powerModule;
