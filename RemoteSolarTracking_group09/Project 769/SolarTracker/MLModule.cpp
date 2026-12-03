/**
 * @file MLModule.cpp
 * @brief Edge Impulse ML Weather & Lighting Classifier (p769 v1.0.2)
 *
 * NOTE: <p769_inferencing.h> is included ONLY inside this .cpp translation unit
 * because it undefines Arduino pin macros (A0, A1, A2). Keeping it isolated here
 * prevents macro collisions in other modules.
 */

#include "MLModule.h"
#include <p769_inferencing.h>
#define HAS_EI_P769_MODEL 1

MLModule g_mlModule;

// Exact wavelength order used in edge_impulse_collector.py CSV_HEADER_SET1 and
// EI_CLASSIFIER_FUSION_AXES_STRING in model_metadata.h:
//   f1_405nm, f2_425nm, fz_450nm, f3_475nm, f4_515nm, f5_550nm,
//   fy_555nm, fxl_600nm, f6_640nm, f7_690nm, f8_745nm, nir_855nm,
//   vis_clear_tl, vis_clear_br
static const uint8_t ML_SPECTRAL_CHANNEL_ORDER[SPEC_CHANNEL_COUNT] = {
    SPEC_F1_405NM,
    SPEC_F2_425NM,
    SPEC_FZ_450NM,
    SPEC_F3_475NM,
    SPEC_F4_515NM,
    SPEC_F5_550NM,
    SPEC_FY_555NM,
    SPEC_FXL_600NM,
    SPEC_F6_640NM,
    SPEC_F7_690NM,
    SPEC_F8_745NM,
    SPEC_NIR_855NM,
    SPEC_CLEAR_A,   // vis_clear_tl
    SPEC_CLEAR_B    // vis_clear_br
};

MLModule::MLModule() : m_available(false) {
}

float MLModule::gainIndexToFactor(uint8_t gainIdx) {
    static const float GAIN_MULTIPLIERS[13] = {
        0.5f, 1.0f, 2.0f, 4.0f, 8.0f, 16.0f, 32.0f,
        64.0f, 128.0f, 256.0f, 512.0f, 1024.0f, 2048.0f
    };
    if (gainIdx > 12) return 1.0f;
    return GAIN_MULTIPLIERS[gainIdx];
}

const char* MLModule::className(uint8_t cls) {
    switch (cls) {
        case ML_CLASS_ARTIFICIAL_LIGHT: return "Artificial light";
        case ML_CLASS_INDOOR:           return "Indoor";
        case ML_CLASS_NO_LIGHT:         return "No light";
        case ML_CLASS_OVERCAST:         return "Overcast";
        case ML_CLASS_SUN:              return "Sun";
        default:                        return "Unknown";
    }
}

bool MLModule::begin() {
#if HAS_EI_P769_MODEL
    m_available = (EI_CLASSIFIER_DSP_INPUT_FRAME_SIZE == 28 && EI_CLASSIFIER_LABEL_COUNT == 5);
    return m_available;
#else
    m_available = false;
    return false;
#endif
}

bool MLModule::update(SystemTelemetry &telemetry) {
#if HAS_EI_P769_MODEL
    if (!m_available) {
        telemetry.ml.isValid = false;
        return false;
    }

    // Build 28-element RAW feature vector matching EI_CLASSIFIER_FUSION_AXES_STRING:
    //   [0..4]   apds_r, apds_g, apds_b, apds_clear, apds_lux
    //   [5..18]  14 AS7343 spectral channels (gain-normalized if NORMALIZE_SPECTRAL_BY_GAIN)
    //   [19..21] spec_gain_x, spec_sat, flicker_hz
    //   [22..24] panel_voltage_V, panel_current_mA, panel_power_mW
    //   [25]     bq_rail_voltage_V
    //   [26..27] temp_C, humidity_pct
    float features[28] = {0.0f};

    features[0] = (float)telemetry.optics.rawRed;
    features[1] = (float)telemetry.optics.rawGreen;
    features[2] = (float)telemetry.optics.rawBlue;
    features[3] = (float)telemetry.optics.rawClear;
    features[4] = telemetry.optics.ambientLux;

    const float gainX = gainIndexToFactor(telemetry.spectral.gainIndex);
    const float normDiv = (Config::ML::NORMALIZE_SPECTRAL_BY_GAIN && gainX >= 0.5f) ? gainX : 1.0f;

    for (uint8_t i = 0; i < SPEC_CHANNEL_COUNT; i++) {
        uint8_t chEnum = ML_SPECTRAL_CHANNEL_ORDER[i];
        features[5 + i] = (float)telemetry.spectral.channels[chEnum] / normDiv;
    }

    features[19] = gainX;
    features[20] = telemetry.spectral.isSaturated ? 1.0f : 0.0f;
    features[21] = (float)telemetry.spectral.flickerHz;

    features[22] = telemetry.power.busVoltageV;
    features[23] = telemetry.power.currentMA;
    features[24] = telemetry.power.powerMW;

    features[25] = telemetry.battery.voltageV;

    features[26] = telemetry.thermal.panelTempC;
    features[27] = telemetry.thermal.relativeHumidity;

    signal_t signal;
    if (numpy::signal_from_buffer(features, EI_CLASSIFIER_DSP_INPUT_FRAME_SIZE, &signal) != 0) {
        return false;
    }

    ei_impulse_result_t result = {0};
    EI_IMPULSE_ERROR err = run_classifier(&signal, &result, false);
    if (err != EI_IMPULSE_OK) {
        return false;
    }

    uint8_t bestIdx  = ML_CLASS_UNKNOWN;
    float   bestProb = -1.0f;

    for (uint8_t i = 0; i < ML_CLASS_COUNT; i++) {
        float val = result.classification[i].value;
        if (val < 0.0f) val = 0.0f;
        if (val > 1.0f) val = 1.0f;
        telemetry.ml.scores[i] = val;
        if (val > bestProb) {
            bestProb = val;
            bestIdx  = i;
        }
    }

    telemetry.ml.predictedClass = bestIdx;
    telemetry.ml.confidence     = bestProb;
    telemetry.ml.isValid        = true;

    // Evaluate environment policy when confidence meets threshold (or overcast + sun combined dominate)
    if (bestProb >= Config::ML::MIN_CONFIDENCE_THRESHOLD) {
        telemetry.ml.isSunCondition       = (bestIdx == ML_CLASS_SUN);
        telemetry.ml.isPowerSaveCondition = (bestIdx == ML_CLASS_OVERCAST ||
                                             bestIdx == ML_CLASS_NO_LIGHT ||
                                             bestIdx == ML_CLASS_INDOOR   ||
                                             bestIdx == ML_CLASS_ARTIFICIAL_LIGHT);
    } else {
        // Fallback comparison between the two outdoor classes we care most about: Sun vs Overcast
        const float sunScore      = telemetry.ml.scores[ML_CLASS_SUN];
        const float overcastScore = telemetry.ml.scores[ML_CLASS_OVERCAST];
        telemetry.ml.isSunCondition       = (sunScore > overcastScore && sunScore >= 0.35f);
        telemetry.ml.isPowerSaveCondition = !telemetry.ml.isSunCondition;
    }

    return true;
#else
    (void)telemetry;
    return false;
#endif
}

