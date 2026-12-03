#pragma once

#include <Arduino.h>

/**
 * @brief Hardware & Software Watchdog Timer for Arduino Nano 33 BLE Sense (nRF52840)
 * Uses the Nordic nRF52840 internal 32.768 kHz hardware Watchdog Timer (WDT)
 * to automatically reboot the system if the main loop freezes or I2C locks up.
 */
class Watchdog {
public:
    Watchdog();

    /**
     * @brief Initialize and start the hardware watchdog timer
     * @param timeoutMs Timeout period before hardware reset (default: 5000 ms)
     * @return true if hardware watchdog was started
     */
    bool begin(uint32_t timeoutMs = 5000);

    /**
     * @brief Feed / refresh the watchdog timer (called regularly from loop())
     */
    void kick();

    /**
     * @brief Check whether the current MCU startup was triggered by a watchdog timeout
     * @return true if the previous execution crashed or hung
     */
    bool wasResetByWatchdog() const { return m_resetByWatchdog; }

    uint32_t getTimeoutMs() const { return m_timeoutMs; }

private:
    uint32_t m_timeoutMs;
    bool     m_initialized;
    bool     m_resetByWatchdog;
};

extern Watchdog g_watchdog;
