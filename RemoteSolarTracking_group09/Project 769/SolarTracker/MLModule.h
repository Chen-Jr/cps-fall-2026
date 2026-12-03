#pragma once

#include <Arduino.h>
#include "Config.h"
#include "Types.h"

/**
 * @brief Edge Impulse ML Weather & Lighting Classifier (p769 v1.0.2)
 *
 * Consumes RAW sensor readings (28 features):
 *   - APDS-9960 (5): apds_r, apds_g, apds_b, apds_clear, apds_lux
 *   - AS7343   (17): 14 spectral channels (gain-normalized) + spec_gain_x + spec_sat + flicker_hz
 *   - INA260    (3): panel_voltage_V, panel_current_mA, panel_power_mW
 *   - BQ25185   (1): bq_rail_voltage_V (battery voltage via divider)
 *   - HS3003    (2): temp_C, humidity_pct
 *
 * Outputs 5 class probabilities:
 *   0: "Artificial light" (ML_CLASS_ARTIFICIAL_LIGHT)
 *   1: "Indoor"           (ML_CLASS_INDOOR)
 *   2: "No light"         (ML_CLASS_NO_LIGHT)
 *   3: "Overcast"         (ML_CLASS_OVERCAST -> low-light outdoor, triggers power saving)
 *   4: "Sun"              (ML_CLASS_SUN      -> normal sunlight, triggers active tracking)
 */
class MLModule {
public:
    MLModule();

    /**
     * @brief Initialize Edge Impulse classifier
     * @return true if the p769_inferencing library is compiled in
     */
    bool begin();

    /**
     * @brief Run 28-feature inference on current RAW telemetry and populate telemetry.ml
     * @param telemetry Master system telemetry (reads raw sensors, writes telemetry.ml)
     * @return true if inference succeeded
     */
    bool update(SystemTelemetry &telemetry);

    bool isAvailable() const { return m_available; }

    /**
     * @brief Convert MLClass enum (0..4) to human-readable label
     */
    static const char* className(uint8_t cls);

    /**
     * @brief Convert AS7343 gain index (0..12) to gain multiplier (0.5x..2048x)
     */
    static float gainIndexToFactor(uint8_t gainIdx);

private:
    bool m_available;
};

extern MLModule g_mlModule;

