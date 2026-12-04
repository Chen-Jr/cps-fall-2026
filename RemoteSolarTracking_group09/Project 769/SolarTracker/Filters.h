#ifndef FILTERS_H
#define FILTERS_H

#include <Arduino.h>

// 1st Layer: Exponential Moving Average
class EMAFilter {
public:
    // alpha: smoothing factor (e.g., 0.1). Lower = smoother
    EMAFilter(float alpha = 0.25f);
    float process(float input);
    void seed(float value);
    float getValue() const { return current_value; }
    bool isInitialized() const { return initialized; }

private:
    float alpha;
    float current_value;
    bool initialized;
};

// 1st Layer: Finite Impulse Response (Moving Average)
#define FIR_SIZE 5
class FIRFilter {
public:
    FIRFilter();
    float process(float input);
    void seed(float value);
    float getValue() const;

private:
    float buffer[FIR_SIZE];
    int index;
    int count;
};

// 2nd Layer: Complementary Filter combining EMA and FIR
class LayeredComplementaryFilter {
public:
    // Tuned for 10s WAKE_SETTLE_MS (~5-10 reads):
    // alpha = 2 / (N + 1) -> alpha = 0.25 at N = 7 (smooths out spike noise while settling within 10s)
    LayeredComplementaryFilter(float ema_alpha = 0.25f);
    float process(float raw_value);

    // Seed / restore last filtered value so wake from sleep never starts from 0
    void seed(float value);
    float getValue() const { return last_output; }

    // Debugging values
    float last_ema;
    float last_fir;
    float last_output;

private:
    EMAFilter ema;
    FIRFilter fir;
};

#endif

