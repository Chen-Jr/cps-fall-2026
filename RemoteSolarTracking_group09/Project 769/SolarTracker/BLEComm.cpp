/**
 * @file BLEComm.cpp
 * @brief BLE GATT Server Implementation for Raspberry Pi 4 Communication
 * 
 * Target MCU: Arduino Nano 33 BLE Sense (Nordic nRF52840)
 * Host SBC:   Raspberry Pi 4 (BLE GATT Client running pi_ble_client.py)
 * 
 * COMMUNICATION ARCHITECTURE:
 * - The Nano 33 BLE acts as a Peripheral (GATT Server), advertising "SolarTracker-MCU".
 * - The Raspberry Pi 4 connects as a Central (GATT Client).
 * - Telemetry is streamed non-blockingly via BLE notifications at 10 Hz.
 * - Remote commands and RTC time synchronizations are received via characteristic write events.
 */

#include "BLEComm.h"
#include "TrackingController.h"
#include "IMUModule.h"
#include "RTCModule.h"
#include "I2CManager.h"
#include "StepHold.h"
#include "DemoRunner.h"
#include "Kinematics.h"
#include "FlashStore.h"

// =============================================================================
// BLE GATT SERVICE & CHARACTERISTIC UUID DEFINITIONS
// =============================================================================
// Custom 128-bit UUIDs generated specifically for this solar tracking system.
// These MUST match the UUIDs defined in the companion script (pi_ble_client.py).
static const char* SERVICE_UUID        = "19B10000-E8F2-537E-4F6C-D104768A1214"; // Solar Tracker Service
static const char* CHAR_TELEMETRY_UUID = "19B10001-E8F2-537E-4F6C-D104768A1214"; // Real-time Telemetry (Notify)
static const char* CHAR_CONTROL_UUID   = "19B10002-E8F2-537E-4F6C-D104768A1214"; // Host Command Ingest (Write)
static const char* CHAR_TIMESYNC_UUID  = "19B10003-E8F2-537E-4F6C-D104768A1214"; // RTC Time Synchronization (Write)
static const char* CHAR_SPECTRUM_UUID  = "19B10004-E8F2-537E-4F6C-D104768A1214"; // AS7343 14-channel spectrum (Notify)

#if HAS_ARDUINO_BLE
// Service container
static BLEService trackerService(SERVICE_UUID);

// Characteristics:
// 1. Telemetry: Read & Notify, payload size = sizeof(BLETelemetryPacket) = 45 bytes
static BLECharacteristic telemetryChar(CHAR_TELEMETRY_UUID, BLERead | BLENotify, sizeof(BLETelemetryPacket));

// 2. Control: Write-only, receives up to 16-byte command packets from Raspberry Pi
static BLECharacteristic controlChar(CHAR_CONTROL_UUID, BLEWrite, 16);

// 3. TimeSync: Write-only, receives 7-byte timestamp packet [YYYY_hi, YYYY_lo, MM, DD, hh, mm, ss]
static BLECharacteristic timeSyncChar(CHAR_TIMESYNC_UUID, BLEWrite, 8);

// 4. Spectrum: Read & Notify, payload size = sizeof(BLESpectrumPacket) = 30 bytes (14 x uint16 + 2)
static BLECharacteristic spectrumChar(CHAR_SPECTRUM_UUID, BLERead | BLENotify, sizeof(BLESpectrumPacket));
#endif

// Global BLEComm singleton instance
BLEComm g_bleComm;

BLEComm::BLEComm()
    : m_initialized(false),
      m_connected(false),
      m_active(true),
      m_homingRequested(false),
      m_lastNotifyMs(0),
      m_lastSpectrumMs(0) {
}

/**
 * @brief Enables or disables BLE advertising (Phase 9 step-and-hold radio window)
 */
void BLEComm::setActive(bool active) {
    if (!m_initialized || active == m_active) return;
    m_active = active;

#if HAS_ARDUINO_BLE
    if (active) {
        BLE.advertise();
    } else {
        BLEDevice central = BLE.central();
        if (central && central.connected()) {
            central.disconnect();
        }
        BLE.stopAdvertise();
        m_connected = false;
    }
#endif
}

/**
 * @brief Initializes Nordic BLE radio, defines GATT services, and begins advertising
 * @param localName Broadcast advertising name visible to Raspberry Pi 4 scans
 * @return true if BLE radio successfully started
 */
bool BLEComm::begin(const char* localName) {
#if HAS_ARDUINO_BLE
    // Start BLE radio stack
    if (!BLE.begin()) {
        return false;
    }

    // Set local device and broadcast name
    BLE.setLocalName(localName);
    BLE.setDeviceName(localName);
    BLE.setAdvertisedService(trackerService);

    // Attach characteristics to service
    trackerService.addCharacteristic(telemetryChar);
    trackerService.addCharacteristic(controlChar);
    trackerService.addCharacteristic(timeSyncChar);
    trackerService.addCharacteristic(spectrumChar);

    // Register service with BLE stack
    BLE.addService(trackerService);

    // Initialize telemetry characteristic with zeros
    BLETelemetryPacket initialPacket = {};
    telemetryChar.writeValue((uint8_t*)&initialPacket, sizeof(initialPacket));
    BLESpectrumPacket initialSpectrum = {};
    spectrumChar.writeValue((uint8_t*)&initialSpectrum, sizeof(initialSpectrum));

    // Begin broadcasting BLE advertising beacons
    BLE.advertise();
    m_initialized = true;
    return true;
#else
    // Hardware BLE library not present (e.g. desktop/simulation build)
    m_initialized = true;
    return true;
#endif
}

/**
 * @brief Parses incoming binary control commands written by Raspberry Pi 4
 * @param data Pointer to raw byte array written to control characteristic
 * @param length Number of bytes in command packet
 * 
 * Command Packet Structure:
 * - CMD 0x01: Set Mode          [0x01, uint8_t TrackingMode]
 * - CMD 0x02: Manual Angles     [0x02, float targetPan (4B), float targetTilt (4B)]
 * - CMD 0x03: Calibrate IMU     [0x03]
 * - CMD 0x04: Toggle Optical    [0x04, uint8_t enable (0 or 1)]
 * - CMD 0x05: Toggle Thermal    [0x05, uint8_t enable (0 or 1)]
 * - CMD 0x06: Trigger I2C Reset [0x06]
 * - CMD 0x07: Step-and-Hold     [0x07, uint8_t enable (0 or 1)]
 */
void BLEComm::handleControlCommand(const uint8_t* data, size_t length) {
    if (data == nullptr || length < 1) return;

    uint8_t cmd = data[0]; // First byte is always the Command ID

    switch (cmd) {
        // Command 0x01: Remote Mode Switching
        case CMD_SET_MODE:
            if (length >= 2) {
                TrackingMode newMode = (TrackingMode)data[1];
                if (newMode == TRACKING_MODE_DEMO) {
                    g_trackingController.setParkOverride(false);
                    g_demoRunner.setActive(true);
                } else {
                    if (g_demoRunner.isActive()) {
                        g_demoRunner.setActive(false);
                    }
                    if (newMode == TRACKING_MODE_MANUAL) {
                        g_trackingController.setParkOverride(false);
                        g_trackingController.setManualOverride(true);
                    } else if (newMode == TRACKING_MODE_PARKED_NIGHT) {
                        // Maintenance Park: stay parked until user explicitly stops parking
                        if (g_stepHold.isEnabled()) {
                            g_stepHold.setEnabled(false);
                        }
                        g_trackingController.setManualOverride(false);
                        g_trackingController.setParkOverride(true);
                        g_servoController.park();
                    } else {
                        g_trackingController.setParkOverride(false);
                        g_trackingController.setManualOverride(false);
                    }
                }
            }
            break;

        // Command 0x02: Manual Pan/Tilt Angle Override
        case CMD_MANUAL_ANGLES:
            if (length >= 9) { // 1 byte command + 4 bytes float Pan + 4 bytes float Tilt
                if (g_demoRunner.isActive()) {
                    g_demoRunner.setActive(false);
                }
                float targetPan = 0.0f;
                float targetTilt = 0.0f;
                memcpy(&targetPan, &data[1], sizeof(float));
                memcpy(&targetTilt, &data[5], sizeof(float));
                // Engage manual mode and dispatch target angles directly to servos
                g_trackingController.setManualOverride(true, targetPan, targetTilt);
            }
            break;

        // Command 0x03: Zero-Calibrate IMU Panel Attitude
        case CMD_CALIBRATE_IMU:
            g_imuModule.calibrateZero();
            break;

        // Command 0x04: Enable/Disable Optical Fine-Tuning Layer
        case CMD_TOGGLE_OPTICAL:
            if (length >= 2) {
                g_trackingController.setOpticalTrimEnabled(data[1] != 0);
            }
            break;

        // Command 0x05: Enable/Disable Thermal Derating Protection (>=25°C)
        case CMD_TOGGLE_THERMAL:
            if (length >= 2) {
                g_trackingController.setThermalDerateEnabled(data[1] != 0);
            }
            break;

        // Command 0x06: Force I2C Hardware Bus Recovery (Clock Toggling)
        case CMD_RECOVER_I2C:
            g_i2cManager.recoverBus();
            break;

        // Command 0x07: Enable/Disable Step-and-Hold low-power scheduling (Phase 9)
        case CMD_STEP_HOLD:
            if (length >= 2) {
                g_stepHold.setEnabled(data[1] != 0);
            }
            break;

        // Command 0x08: Trigger Phase 9b Step 5 safe 2.5 deg tilt probe + compass homing
        case CMD_RUN_HOMING:
            m_homingRequested = true;
            break;

        // Command 0x09: Toggle Phase 11 Fixed-Path Demonstration & 3-Singularity Test Mode
        case CMD_DEMO_MODE:
            if (length >= 2) {
                if (data[1] != 0) {
                    g_trackingController.setParkOverride(false);
                }
                g_demoRunner.setActive(data[1] != 0);
            }
            break;

        // Command 0x0A: Switch between 360-deg (1:2 gear) and 180-deg (1:1 direct) Yaw Mode
        case CMD_YAW_RANGE_MODE:
            if (length >= 2) {
                const bool yaw180  = (data[1] != 0);
                const bool wasDemo = g_demoRunner.isActive();
                if (wasDemo) {
                    g_demoRunner.setActive(false);
                }
                Kinematics::setYaw180Mode(yaw180, true);
                g_flashStore.saveYawMode(yaw180,
                                         Kinematics::getYawServo0PanelDeg(),
                                         Kinematics::activeYawGearRatio());
                if (wasDemo) {
                    g_demoRunner.setActive(true);
                }
            }
            break;

        // Command 0x0B: Toggle / Set Pan Servo CW/CCW Direction Inversion (smooth, zero jump)
        case CMD_PAN_INVERT:
            if (length >= 2) {
                const bool inv     = (data[1] != 0);
                const bool wasDemo = g_demoRunner.isActive();
                if (wasDemo) {
                    g_demoRunner.setActive(false);
                }
                g_servoController.setPanInvertedSmooth(inv);
                g_flashStore.savePanInverted(inv, g_servoController.getCurrentPan());
                if (wasDemo) {
                    g_demoRunner.setActive(true);
                }
            }
            break;

        default:
            // Unknown command code: ignored
            break;
    }
}

/**
 * @brief Parses incoming RTC time synchronization packets from Raspberry Pi 4
 * @param data 7-byte binary payload: [year_hi, year_lo, month, day, hour, min, sec]
 * @param length Byte count
 * 
 * Enables the Raspberry Pi (connected to internet/NTP) to periodically sync
 * the DS3231 RTC without needing an internet connection or GPS on the MCU.
 */
void BLEComm::handleTimeSync(const uint8_t* data, size_t length) {
    if (data == nullptr || length < 7) return;

    // Decode 16-bit big-endian year
    uint16_t year = ((uint16_t)data[0] << 8) | data[1];

    SystemDateTime newTime = {
        .year   = year,
        .month  = data[2],
        .day    = data[3],
        .hour   = data[4],
        .minute = data[5],
        .second = data[6],
        .isValid = true
    };

    // Update time in DS3231 real-time clock
    g_rtcModule.setDateTime(newTime);
}

/**
 * @brief Main periodic routine called from scheduler at 10 Hz
 * 1. Polls BLE event queue (non-blocking)
 * 2. Checks client connection status
 * 3. Processes pending write commands from Pi 4
 * 4. Packs and transmits telemetry notifications to Pi 4
 */
void BLEComm::update(const SystemTelemetry &telemetry) {
    if (!m_initialized || !m_active) return;

#if HAS_ARDUINO_BLE
    // Poll the BLE radio stack for events (connects, disconnects, characteristic writes)
    BLE.poll();

    // Check if Raspberry Pi 4 GATT Client is currently connected
    BLEDevice central = BLE.central();
    m_connected = central && central.connected();

    if (m_connected) {
        // Process incoming commands from Pi 4
        if (controlChar.written()) {
            handleControlCommand(controlChar.value(), controlChar.valueLength());
        }

        // Process incoming RTC time synchronization from Pi 4
        if (timeSyncChar.written()) {
            handleTimeSync(timeSyncChar.value(), timeSyncChar.valueLength());
        }

        // Transmit telemetry notification at configured interval (10 Hz = 100 ms)
        uint32_t now = millis();
        if (now - m_lastNotifyMs >= Config::Intervals::BLE_UPDATE_MS) {
            m_lastNotifyMs = now;

            // Pack structured telemetry into tightly packed binary packet
            // Uses FilteredSensorData when valid so the Raspberry Pi receives smoothed sensor outputs,
            // plus the 5 Edge Impulse ML outputs computed from the raw sensor inputs.
            const bool useFiltered = telemetry.filtered.isValid;
            BLETelemetryPacket packet = {
                .timestampMs      = telemetry.timestampMs,
                .currentPanDeg    = telemetry.servo.panCurrentDeg,
                .currentTiltDeg   = telemetry.servo.tiltCurrentDeg,
                .sunAzimuthDeg    = telemetry.sun.azimuthDeg,
                .sunElevationDeg  = telemetry.sun.elevationDeg,
                .imuPitchDeg      = telemetry.imu.pitchDeg,
                .imuRollDeg       = telemetry.imu.rollDeg,
                .panelTempC       = useFiltered ? telemetry.filtered.panelTempC      : telemetry.thermal.panelTempC,
                .ambientLux       = useFiltered ? telemetry.filtered.ambientLux      : telemetry.optics.ambientLux,
                .batteryVoltage   = useFiltered ? telemetry.filtered.batteryVoltageV : telemetry.batteryVoltage,
                .trackingMode     = (uint8_t)telemetry.mode,
                .errorFlags       = telemetry.errorFlags,
                .panelBusVoltageV = useFiltered ? telemetry.filtered.busVoltageV     : telemetry.power.busVoltageV,
                .panelCurrentMA   = useFiltered ? telemetry.filtered.currentMA       : telemetry.power.currentMA,
                .panelPowerMW     = useFiltered ? telemetry.filtered.powerMW         : telemetry.power.powerMW,
                .statusBits       = (uint8_t)(
                    (telemetry.power.isValid             ? BLE_STATUS_POWER_VALID      : 0) |
                    (telemetry.battery.isChargingInferred ? BLE_STATUS_CHARGING         : 0) |
                    (telemetry.battery.isLow             ? BLE_STATUS_BATTERY_LOW      : 0) |
                    (telemetry.battery.isCritical        ? BLE_STATUS_BATTERY_CRITICAL : 0) |
                    (telemetry.spectral.isValid          ? BLE_STATUS_SPECTRAL_VALID   : 0) |
                    (telemetry.ml.isValid                ? BLE_STATUS_ML_VALID         : 0) |
                    (Kinematics::isYaw180Mode()          ? BLE_STATUS_YAW_180_MODE     : 0) |
                    (g_servoController.isPanInverted()   ? BLE_STATUS_PAN_INVERTED     : 0)),
                .mlPredictedClass = telemetry.ml.isValid ? telemetry.ml.predictedClass : (uint8_t)ML_CLASS_UNKNOWN,
                .mlScores         = {
                    telemetry.ml.scores[ML_CLASS_ARTIFICIAL_LIGHT],
                    telemetry.ml.scores[ML_CLASS_INDOOR],
                    telemetry.ml.scores[ML_CLASS_NO_LIGHT],
                    telemetry.ml.scores[ML_CLASS_OVERCAST],
                    telemetry.ml.scores[ML_CLASS_SUN]
                }
            };

            // Send notification to Raspberry Pi 4
            telemetryChar.writeValue((uint8_t*)&packet, sizeof(packet));
        }

        // Transmit the 14-channel spectrum at its own (slower) cadence, only if a frame exists
        if (telemetry.spectral.isValid &&
            (now - m_lastSpectrumMs >= Config::Intervals::SPECTRAL_UPDATE_MS)) {
            m_lastSpectrumMs = now;

            const bool useFiltered = telemetry.filtered.isValid;
            BLESpectrumPacket spectrum = {};
            for (uint8_t i = 0; i < SPEC_CHANNEL_COUNT; i++) {
                spectrum.channels[i] = useFiltered
                    ? telemetry.filtered.spectralChannels[i]
                    : telemetry.spectral.channels[i];
            }
            spectrum.gainIndex = telemetry.spectral.gainIndex;
            spectrum.flags     = telemetry.spectral.isSaturated ? 0x01 : 0x00;
            spectrum.flickerHz = telemetry.spectral.flickerHz;
            spectrumChar.writeValue((uint8_t*)&spectrum, sizeof(spectrum));
        }
    }
#endif
}
