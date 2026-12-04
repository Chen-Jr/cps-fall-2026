#include "Filters.h"
#include <math.h>

// --- EMAFilter ---
EMAFilter::EMAFilter(float alpha)
    : alpha(alpha), current_value(0.0f), initialized(false) {}

void EMAFilter::seed(float value) {
    if (isnan(value)) return;
    current_value = value;
    initialized   = true;
}

float EMAFilter::process(float input) {
    if (isnan(input)) return current_value;

    if (!initialized) {
        current_value = input;
        initialized = true;
    } else {
        current_value = alpha * input + (1.0f - alpha) * current_value;
    }
    return current_value;
}

// --- FIRFilter ---
FIRFilter::FIRFilter() : index(0), count(0) {
    for (int i = 0; i < FIR_SIZE; i++) {
        buffer[i] = 0.0f;
    }
}

void FIRFilter::seed(float value) {
    if (isnan(value)) return;
    for (int i = 0; i < FIR_SIZE; i++) {
        buffer[i] = value;
    }
    index = 0;
    count = FIR_SIZE;
}

float FIRFilter::getValue() const {
    if (count == 0) return 0.0f;
    float sum = 0.0f;
    for (int i = 0; i < count; i++) {
        sum += buffer[i];
    }
    return sum / (float)count;
}

float FIRFilter::process(float input) {
    if (isnan(input)) {
        return getValue();
    }

    buffer[index] = input;
    index = (index + 1) % FIR_SIZE;
    if (count < FIR_SIZE) count++;

    float sum = 0.0f;
    for (int i = 0; i < count; i++) {
        sum += buffer[i];
    }
    return sum / (float)count;
}

// --- LayeredComplementaryFilter ---
LayeredComplementaryFilter::LayeredComplementaryFilter(float ema_alpha)
    : last_ema(0.0f), last_fir(0.0f), last_output(0.0f), ema(ema_alpha), fir() {}

void LayeredComplementaryFilter::seed(float value) {
    if (isnan(value)) return;
    ema.seed(value);
    fir.seed(value);
    last_ema    = value;
    last_fir    = value;
    last_output = value;
}

float LayeredComplementaryFilter::process(float raw_value) {
    last_ema = ema.process(raw_value);
    last_fir = fir.process(raw_value);

    // Complementary fusion: 95.45% EMA (low pass) + 4.55% FIR (5-sample moving average)
    last_output = (0.9545f * last_ema) + (0.0455f * last_fir);
    return last_output;
}

