#pragma once

#include <Arduino.h>
#include "Config.h"
#include "Types.h"
#include <ArduinoBLE.h>
#define HAS_ARDUINO_BLE 1

/**
 * @brief Packed Telemetry Packet transmitted to Raspberry Pi over BLE
 * Designed for effortless unpacking in Python on the Pi via `struct.unpack('<I9fBI3fBB5f', data)`
 * Rev 2: appended panel voltage/current/power (INA260) and a status bitfield (58 bytes).
 * Rev 3: appended Edge Impulse v1.0.2 5-class ML outputs (predicted class + 5 float scores = 79 bytes total).
 */
struct __attribute__((packed)) BLETelemetryPacket {
    uint32_t timestampMs;
    float    currentPanDeg;
    float    currentTiltDeg;
    float    sunAzimuthDeg;
    float    sunElevationDeg;
    float    imuPitchDeg;
    float    imuRollDeg;
    float    panelTempC;
    float    ambientLux;
    float    batteryVoltage;
    uint8_t  trackingMode;
    uint32_t errorFlags;
    float    panelBusVoltageV;   // INA260 panel voltage (V)
    float    panelCurrentMA;     // INA260 panel current (mA)
    float    panelPowerMW;       // INA260 panel power (mW)
    uint8_t  statusBits;         // See BLE_STATUS_* below
    uint8_t  mlPredictedClass;   // 0=Artificial light, 1=Indoor, 2=No light, 3=Overcast, 4=Sun, 255=Unknown
    float    mlScores[ML_CLASS_COUNT]; // [0]=Artificial, [1]=Indoor, [2]=No light, [3]=Overcast, [4]=Sun
};

// statusBits layout for BLETelemetryPacket
constexpr uint8_t BLE_STATUS_POWER_VALID      = (1 << 0); // INA260 reading is valid
constexpr uint8_t BLE_STATUS_CHARGING         = (1 << 1); // Charging inferred (panel power + battery not full)
constexpr uint8_t BLE_STATUS_BATTERY_LOW      = (1 << 2);
constexpr uint8_t BLE_STATUS_BATTERY_CRITICAL = (1 << 3);
constexpr uint8_t BLE_STATUS_SPECTRAL_VALID   = (1 << 4); // Spectrum characteristic holds a valid frame
constexpr uint8_t BLE_STATUS_ML_VALID         = (1 << 5); // Edge Impulse ML output is valid
constexpr uint8_t BLE_STATUS_YAW_180_MODE     = (1 << 6); // 1 = 180-deg (1:1) yaw mode, 0 = 360-deg (1:2) yaw mode
constexpr uint8_t BLE_STATUS_PAN_INVERTED     = (1 << 7); // 1 = Pan PWM direction inverted (CCW->CW mount adaptation)

/**
 * @brief Spectrum packet (AS7343, 14 channels of counts + flickerHz), 32 bytes
 * Kept on its own characteristic so the main telemetry packet stays small.
 * Python: `struct.unpack('<14HBBH', data)`. Channel order matches SpectralChannel in Types.h:
 * F1 405, F2 425, F3 475, F4 515, F5 550, F6 640, F7 690, F8 745, FZ 450, FY 555, FXL 600,
 * NIR 855, CLEAR_A, CLEAR_B.
 */
struct __attribute__((packed)) BLESpectrumPacket {
    uint16_t channels[SPEC_CHANNEL_COUNT];
    uint8_t  gainIndex;          // AS7343 gain code the frame was taken at
    uint8_t  flags;              // bit0 = saturated
    uint16_t flickerHz;          // Detected mains flicker frequency (0, 100, or 120 Hz; unfiltered)
};

/**
 * @brief BLE GATT Server Interface for Raspberry Pi 4 Communication
 * Acts as a GATT Server (Peripheral) advertising telemetry notifications and
 * receiving control commands and RTC time synchronization from the Pi 4 GATT Client.
 */
class BLEComm {
public:
    enum CommandId : uint8_t {
        CMD_SET_MODE          = 0x01,  // Param: uint8_t TrackingMode
        CMD_MANUAL_ANGLES     = 0x02,  // Param: float targetPan, float targetTilt
        CMD_CALIBRATE_IMU     = 0x03,  // Param: none
        CMD_TOGGLE_OPTICAL    = 0x04,  // Param: uint8_t enable (0 or 1)
        CMD_TOGGLE_THERMAL    = 0x05,  // Param: uint8_t enable (0 or 1)
        CMD_RECOVER_I2C       = 0x06,  // Param: none
        CMD_STEP_HOLD         = 0x07,  // Param: uint8_t enable (0 = continuous tracking, 1 = step-and-hold)
        CMD_RUN_HOMING        = 0x08,  // Param: none (Phase 9b Step 5: safe 2.5 deg tilt probe + compass homing)
        CMD_DEMO_MODE         = 0x09,  // Param: uint8_t enable (0 = normal solar tracking, 1 = Phase 11 fixed-path demo)
        CMD_YAW_RANGE_MODE    = 0x0A,  // Param: uint8_t yaw180 (0 = 360-deg 1:2 gear, 1 = 180-deg 1:1 direct + flip)
        CMD_PAN_INVERT        = 0x0B   // Param: uint8_t invert (0 = normal CW, 1 = inverted Pan PWM for direct/CCW mounts)
    };

    BLEComm();

    /**
     * @brief Initialize BLE peripheral, define GATT services and start advertising
     * @param localName Device broadcast name (default: "SolarTracker-MCU")
     * @return true if BLE hardware started successfully
     */
    bool begin(const char* localName = "SolarTracker-MCU");

    /**
     * @brief Periodic non-blocking BLE poll and telemetry notification dispatcher
     * (called at 10-20 Hz from taskPollBLE)
     * @param telemetry Master telemetry state to transmit
     */
    void update(const SystemTelemetry &telemetry);

    /**
     * @brief Check if Raspberry Pi 4 or host device is currently connected
     * @return true if BLE central device is connected
     */
    bool isConnected() const { return m_connected; }

    /**
     * @brief Turn BLE advertising on/off (Phase 9: BLE is only up in a short window after each wake)
     * Turning it off also drops any connected central.
     */
    void setActive(bool active);
    bool isActive() const { return m_active; }

    /** @brief Returns true once if BLE CMD_RUN_HOMING (0x08) was requested */
    bool consumeHomingRequest() {
        bool r = m_homingRequested;
        m_homingRequested = false;
        return r;
    }

private:
    bool     m_initialized;
    bool     m_connected;
    bool     m_active;
    bool     m_homingRequested;
    uint32_t m_lastNotifyMs;
    uint32_t m_lastSpectrumMs;

    void handleControlCommand(const uint8_t* data, size_t length);
    void handleTimeSync(const uint8_t* data, size_t length);
};

extern BLEComm g_bleComm;
