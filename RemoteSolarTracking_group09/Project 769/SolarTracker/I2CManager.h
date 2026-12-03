#pragma once

#include <Arduino.h>
#include <Wire.h>
#include "Config.h"
#include "Types.h"

/**
 * @brief I2C Bus Monitor, Error Detection & Hardware Bus Recovery Manager
 * Detects frozen I2C transactions, missing sensor ACKs, and performs
 * clock-toggling bus recovery when a slave device holds SDA LOW.
 */
class I2CManager {
public:
    I2CManager();

    /**
     * @brief Initialize I2C bus with error recovery capability
     * @param wireInstance TwoWire bus reference (default: Wire)
     * @param clockSpeedHz I2C clock frequency (default: 400kHz)
     * @return true if initialized
     */
    bool begin(TwoWire &wireInstance = Wire, uint32_t clockSpeedHz = 400000);

    /**
     * @brief Pings an I2C slave address to verify acknowledgment
     * @param address 7-bit I2C device address
     * @return true if device acknowledged (ACK)
     */
    bool pingDevice(uint8_t address);

    /**
     * @brief Logs an I2C transmission status code. If consecutive failures exceed
     * the threshold, automatic bus clear/recovery is initiated.
     * @param address I2C device address
     * @param status Status returned from Wire.endTransmission()
     * @return true if transaction succeeded (status == 0)
     */
    bool logTransaction(uint8_t address, uint8_t status);

    /**
     * @brief Performs standard NXP I2C bus clear sequence to release stuck slaves
     * Toggles SCL up to 9 clock pulses until SDA is released, then asserts STOP.
     * @param sdaPin GPIO pin for SDA (default A4 on Nano 33 BLE)
     * @param sclPin GPIO pin for SCL (default A5 on Nano 33 BLE)
     * @return true if SDA line is successfully released
     */
    bool recoverBus(uint8_t sdaPin = A4, uint8_t sclPin = A5);

    /**
     * @brief Scans the entire 7-bit address range and optionally prints active devices
     * @param outStream Optional Stream (e.g. &Serial) to print table
     * @return Number of active devices discovered
     */
    uint8_t scanBus(Stream* outStream = nullptr);

    /**
     * @brief Check if bus is currently marked healthy
     */
    bool isHealthy() const { return m_consecutiveErrors < MAX_CONSECUTIVE_ERRORS; }

    uint32_t getTotalErrors() const { return m_totalErrorCount; }
    uint32_t getRecoveryCount() const { return m_recoveryCount; }

private:
    TwoWire* m_wire;
    uint32_t m_clockSpeed;
    uint8_t  m_consecutiveErrors;
    uint32_t m_totalErrorCount;
    uint32_t m_recoveryCount;

    static constexpr uint8_t MAX_CONSECUTIVE_ERRORS = 3;
};

extern I2CManager g_i2cManager;
