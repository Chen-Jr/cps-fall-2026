#include "I2CManager.h"

I2CManager g_i2cManager;

I2CManager::I2CManager()
    : m_wire(&Wire),
      m_clockSpeed(400000),
      m_consecutiveErrors(0),
      m_totalErrorCount(0),
      m_recoveryCount(0) {
}

bool I2CManager::begin(TwoWire &wireInstance, uint32_t clockSpeedHz) {
    m_wire = &wireInstance;
    m_clockSpeed = clockSpeedHz;

    m_wire->begin();
    m_wire->setClock(m_clockSpeed);

    m_consecutiveErrors = 0;
    return true;
}

bool I2CManager::pingDevice(uint8_t address) {
    m_wire->beginTransmission(address);
    uint8_t status = m_wire->endTransmission();
    return logTransaction(address, status);
}

bool I2CManager::logTransaction(uint8_t address, uint8_t status) {
    if (status == 0) {
        // Success: clear consecutive counter
        m_consecutiveErrors = 0;
        return true;
    }

    // Failure: track and initiate recovery if persistent
    m_consecutiveErrors++;
    m_totalErrorCount++;

    if (m_consecutiveErrors >= MAX_CONSECUTIVE_ERRORS) {
        recoverBus();
    }

    return false;
}

bool I2CManager::recoverBus(uint8_t sdaPin, uint8_t sclPin) {
    // 1. Release TwoWire peripheral
    m_wire->end();

    // 2. Configure pins as inputs with pull-up to check line states
    pinMode(sdaPin, INPUT_PULLUP);
    pinMode(sclPin, INPUT_PULLUP);
    delayMicroseconds(10);

    bool sdaStuckLow = (digitalRead(sdaPin) == LOW);

    // 3. If SDA is stuck LOW by a confused slave, pulse SCL up to 16 times
    if (sdaStuckLow) {
        pinMode(sclPin, OUTPUT);

        for (uint8_t i = 0; i < 16; ++i) {
            digitalWrite(sclPin, LOW);
            delayMicroseconds(10);
            digitalWrite(sclPin, HIGH);
            delayMicroseconds(10);

            // Check if slave has released SDA
            if (digitalRead(sdaPin) == HIGH) {
                break;
            }
        }
    }

    // 4. Force a clean I2C STOP condition
    pinMode(sdaPin, OUTPUT);
    digitalWrite(sdaPin, LOW);
    delayMicroseconds(10);

    pinMode(sclPin, OUTPUT);
    digitalWrite(sclPin, HIGH);
    delayMicroseconds(10);

    digitalWrite(sdaPin, HIGH);
    delayMicroseconds(10);

    // 5. Release GPIO control back to peripheral
    pinMode(sdaPin, INPUT);
    pinMode(sclPin, INPUT);

    // 6. Reinitialize TwoWire peripheral
    m_wire->begin();
    m_wire->setClock(m_clockSpeed);

    m_consecutiveErrors = 0;
    m_recoveryCount++;

    return true;
}

uint8_t I2CManager::scanBus(Stream* outStream) {
    uint8_t devicesFound = 0;

    if (outStream != nullptr) {
        outStream->println(F("\n[I2C] Scanning I2C Bus for connected devices..."));
    }

    for (uint8_t address = 1; address < 127; ++address) {
        m_wire->beginTransmission(address);
        uint8_t error = m_wire->endTransmission();

        if (error == 0) {
            devicesFound++;
            if (outStream != nullptr) {
                outStream->print(F("[I2C] Device found at address 0x"));
                if (address < 16) outStream->print('0');
                outStream->print(address, HEX);

                // Identify known tracker sensors
                if (address == Config::I2C::DS3231_RTC_ADDR) {
                    outStream->print(F(" (DS3231 RTC)"));
                } else if (address == Config::I2C::INA260_ADDR) {
                    outStream->print(F(" (INA260 Power Monitor)"));
                } else if (address == Config::I2C::AS7343_ADDR) {
                    outStream->print(F(" (AS7343 Spectral / APDS9960)"));
                } else if (address == Config::I2C::LSM9DS1_ACC_GYRO) {
                    outStream->print(F(" (LSM9DS1 IMU Acc/Gyro)"));
                } else if (address == Config::I2C::LSM9DS1_MAG) {
                    outStream->print(F(" (LSM9DS1 IMU Magnetometer)"));
                } else if (address == Config::I2C::HTS221_TEMP_ADDR) {
                    outStream->print(F(" (HTS221 Temp/Hum)"));
                } else if (address == Config::I2C::HS3003_TEMP_ADDR) {
                    outStream->print(F(" (HS3003 Temp/Hum)"));
                } else if (address == Config::I2C::LTR390_UV_ADDR) {
                    outStream->print(F(" (LTR390 UV Sensor)"));
                }
                outStream->println();
            }
        }
    }

    if (outStream != nullptr) {
        outStream->print(F("[I2C] Scan complete. Total devices: "));
        outStream->println(devicesFound);
    }

    return devicesFound;
}
