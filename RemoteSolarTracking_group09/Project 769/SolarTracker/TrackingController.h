#pragma once

#include <Arduino.h>
#include "Config.h"
#include "Types.h"
#include "ServoController.h"

/**
 * @brief Hybrid Solar Tracking & Thermal Derating Control Engine
 * Fuses:
 * 1. Astronomical Sun-Path (RTC DS3231) -> Primary target angles
 * 2. Thermal Monitoring (HTS221/HS3003) -> Derates angle when T >= 25 C to shed heat
 * 3. Optical Sensors (APDS9960 / Photodiodes) -> Fine-tune adjustments under sunny conditions
 * 4. Closed-loop IMU Feedback (LSM9DS1) -> Validates panel physical attitude matches commands
 */
class TrackingController {
public:
    TrackingController();

    /**
     * @brief Initialize tracking controller
     */
    void begin();

    /**
     * @brief Main decision cycle (called at 5 Hz from scheduler)
     * Evaluates current system telemetry and commands servos accordingly.
     * @param telemetry Reference to master system telemetry container
     */
    void update(SystemTelemetry &telemetry);

    /**
     * @brief Set manual override mode
     * @param enable If true, enters manual mode and accepts direct pan/tilt commands
     * @param manualPan Target pan angle in degrees
     * @param manualTilt Target tilt angle in degrees
     */
    void setManualOverride(bool enable, float manualPan = 90.0f, float manualTilt = 45.0f);

    /**
     * @brief Latch maintenance park mode: holds the panel parked even during daytime
     *        until explicitly cleared by the user (e.g. Resume Tracking / another mode).
     */
    void setParkOverride(bool enable) { m_parkOverride = enable; }
    bool isParkOverride() const { return m_parkOverride; }

    /**
     * @brief Enable/disable optical fine-tuning layer
     */
    void setOpticalTrimEnabled(bool enable) { m_opticalTrimEnabled = enable; }

    /**
     * @brief Enable/disable thermal derating protection
     */
    void setThermalDerateEnabled(bool enable) { m_thermalDerateEnabled = enable; }
    bool isThermalDerateEnabled() const { return m_thermalDerateEnabled; }

    /**
     * @brief Retrieve closed-loop tracking discrepancy between servo command and IMU feedback
     * @param outPitchDiscrepancy Difference between commanded tilt and measured panel pitch
     * @param outRollDiscrepancy Panel roll tilt
     */
    void getOrientationDiscrepancy(float &outPitchDiscrepancy, float &outRollDiscrepancy) const;

private:
    bool  m_manualMode;
    bool  m_parkOverride;
    float m_manualPan;
    float m_manualTilt;

    bool  m_opticalTrimEnabled;
    bool  m_thermalDerateEnabled;

    float m_lastPitchDiscrepancy;
    float m_lastRollDiscrepancy;

    static float clamp(float value, float minVal, float maxVal);
};

extern TrackingController g_trackingController;
