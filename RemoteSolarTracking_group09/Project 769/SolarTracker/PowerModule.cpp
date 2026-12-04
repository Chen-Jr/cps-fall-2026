#include "PowerModule.h"
#include "I2CManager.h"

// -----------------------------------------------------------------------------
// INA260 Register Map
// -----------------------------------------------------------------------------
static constexpr uint8_t INA260_REG_CONFIG        = 0x00; // Configuration
static constexpr uint8_t INA260_REG_CURRENT       = 0x01; // Current, signed, 1.25 mA/LSB
static constexpr uint8_t INA260_REG_BUS_VOLTAGE   = 0x02; // Bus voltage, 1.25 mV/LSB
static constexpr uint8_t INA260_REG_POWER         = 0x03; // Power, 10 mW/LSB
static constexpr uint8_t INA260_REG_MANUF_ID      = 0xFE; // Manufacturer ID (0x5449 = "TI")
static constexpr uint8_t INA260_REG_DIE_ID        = 0xFF; // Die ID (upper 12 bits = 0x227)

static constexpr uint16_t INA260_MANUF_ID         = 0x5449;
static constexpr uint16_t INA260_DIE_ID_MASKED    = 0x2270; // Die ID with revision bits masked off

// Config register layout: bits 14:12 fixed 110, AVG [11:9], VBUSCT [8:6], ISHCT [5:3], MODE [2:0]
// AVG = 010 (16 samples), VBUSCT = 100 (1.1 ms), ISHCT = 100 (1.1 ms)
static constexpr uint16_t INA260_CONFIG_BASE      = 0x6000 | (0b010 << 9) | (0b100 << 6) | (0b100 << 3);
static constexpr uint16_t INA260_MODE_CONTINUOUS  = 0b111; // Shunt + bus, continuous
static constexpr uint16_t INA260_MODE_SHUTDOWN    = 0b000; // Power-down

// LSB sizes
static constexpr float INA260_VOLTAGE_LSB_V       = 0.00125f; // 1.25 mV
static constexpr float INA260_CURRENT_LSB_MA      = 1.25f;    // 1.25 mA
static constexpr float INA260_POWER_LSB_MW        = 10.0f;    // 10 mW

PowerModule g_powerModule;

PowerModule::PowerModule()
    : m_wire(&Wire), m_address(Config::I2C::INA260_ADDR), m_online(false) {
}

bool PowerModule::readRegister(uint8_t reg, uint16_t &value) {
    m_wire->beginTransmission(m_address);
    m_wire->write(reg);
    if (m_wire->endTransmission() != 0) {
        return false;
    }
    if (m_wire->requestFrom(m_address, (uint8_t)2) != 2) {
        return false;
    }
    // INA260 registers are 16-bit, MSB first
    uint8_t msb = m_wire->read();
    uint8_t lsb = m_wire->read();
    value = ((uint16_t)msb << 8) | lsb;
    return true;
}

bool PowerModule::writeRegister(uint8_t reg, uint16_t value) {
    m_wire->beginTransmission(m_address);
    m_wire->write(reg);
    m_wire->write((uint8_t)(value >> 8));
    m_wire->write((uint8_t)(value & 0xFF));
    return m_wire->endTransmission() == 0;
}

bool PowerModule::begin(TwoWire &wireInstance, uint8_t address) {
    m_wire    = &wireInstance;
    m_address = address;
    m_online  = false;

    // Verify identity: manufacturer ID and die ID must match an INA260
    uint16_t manuf = 0;
    uint16_t die   = 0;
    if (!readRegister(INA260_REG_MANUF_ID, manuf) || manuf != INA260_MANUF_ID) {
        return false;
    }
    if (!readRegister(INA260_REG_DIE_ID, die) || (die & 0xFFF0) != INA260_DIE_ID_MASKED) {
        return false;
    }

    // 16-sample averaging gives a stable reading for slowly changing solar power
    if (!writeRegister(INA260_REG_CONFIG, INA260_CONFIG_BASE | INA260_MODE_CONTINUOUS)) {
        return false;
    }

    m_online = true;
    return true;
}

bool PowerModule::update(PowerReading &outReading) {
    if (!m_online) {
        outReading.isValid = false;
        return false;
    }

    uint16_t rawVoltage = 0;
    uint16_t rawCurrent = 0;
    uint16_t rawPower   = 0;

    if (!readRegister(INA260_REG_BUS_VOLTAGE, rawVoltage) ||
        !readRegister(INA260_REG_CURRENT, rawCurrent) ||
        !readRegister(INA260_REG_POWER, rawPower)) {
        g_i2cManager.logTransaction(m_address, 1);
        outReading.isValid = false;
        return false;
    }
    g_i2cManager.logTransaction(m_address, 0);

    outReading.busVoltageV = (float)rawVoltage * INA260_VOLTAGE_LSB_V;
    outReading.currentMA   = (float)((int16_t)rawCurrent) * INA260_CURRENT_LSB_MA; // Two's complement
    outReading.powerMW     = (float)rawPower * INA260_POWER_LSB_MW;
    outReading.isValid     = true;
    return true;
}

bool PowerModule::sleep() {
    if (!m_online) return false;
    return writeRegister(INA260_REG_CONFIG, INA260_CONFIG_BASE | INA260_MODE_SHUTDOWN);
}

bool PowerModule::wake() {
    if (!m_online) return false;
    return writeRegister(INA260_REG_CONFIG, INA260_CONFIG_BASE | INA260_MODE_CONTINUOUS);
}
