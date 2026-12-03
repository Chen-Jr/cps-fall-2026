#include "Watchdog.h"

#if defined(NRF52_SERIES) || defined(ARDUINO_ARDUINO_NANO33BLE) || defined(TARGET_NRF52840) || defined(__NRF52840__)
    #include <nrf.h>
    #define HAS_NRF52_WDT 1
#else
    #define HAS_NRF52_WDT 0
#endif

Watchdog g_watchdog;

Watchdog::Watchdog()
    : m_timeoutMs(5000),
      m_initialized(false),
      m_resetByWatchdog(false) {
}

bool Watchdog::begin(uint32_t timeoutMs) {
    m_timeoutMs = timeoutMs;

#if HAS_NRF52_WDT
    // 1. Check if the chip previously rebooted due to a Watchdog timeout
    if (NRF_POWER->RESETREAS & POWER_RESETREAS_DOG_Msk) {
        m_resetByWatchdog = true;
        NRF_POWER->RESETREAS = POWER_RESETREAS_DOG_Msk; // Clear the reset flag
    } else {
        m_resetByWatchdog = false;
    }

    // 2. Configure Watchdog behaviour: keep running in sleep mode, pause while halted by debugger
    NRF_WDT->CONFIG = (WDT_CONFIG_SLEEP_Run << WDT_CONFIG_SLEEP_Pos) |
                      (WDT_CONFIG_HALT_Pause << WDT_CONFIG_HALT_Pos);

    // 3. Set counter reload value (CRV) based on 32.768 kHz LFCLK ticks
    NRF_WDT->CRV = (uint32_t)(((uint64_t)m_timeoutMs * 32768ULL) / 1000ULL);

    // 4. Enable reload request channel 0
    NRF_WDT->RREN |= WDT_RREN_RR0_Msk;

    // 5. Start the Watchdog timer task
    NRF_WDT->TASKS_START = 1;

    m_initialized = true;
    return true;
#else
    // Software fallback / simulated mode
    m_initialized = true;
    return true;
#endif
}

void Watchdog::kick() {
#if HAS_NRF52_WDT
    if (m_initialized) {
        // Feed the watchdog with the hardware reload key (0x6E524635)
        NRF_WDT->RR[0] = WDT_RR_RR_Reload;
    }
#endif
}
