// soil + capacitive moisture sensor chip. uses the firmware calibration (3000 dry, 1200 wet),
// dries over time and gets wet while PUMP is high. attributes:
//   Mode            0 = physics (drying + pump), 1 = manual (use the Manual moisture slider)
//   Manual moisture moisture % used in manual mode
//   Drying rate     % per simulated minute
//   Pump wetting    % per second while the pump runs
//   Sensor fault    0 = none, 1 = wire disconnected (0 V), 2 = sensor pulled out of soil (reads air)

#include "wokwi-api.h"
#include <stdio.h>
#include <stdlib.h>

#define TICK_US 100000          // 100 ms

typedef struct {
  pin_t    sig, pump;
  uint32_t attr_mode, attr_manual, attr_dry, attr_wet_rate, attr_fault;
  uint32_t raw_dry, raw_wet;
  float    moisture;            // % in physics mode
  int      last_reported;
} chip_t;

// wokwi's ADC is 0-5 V = 0-4095 (found by testing), so scale to 5 V
#define ADC_FULL_SCALE_V 5.0f
static float raw_to_volts(float raw) { return raw / 4095.0f * ADC_FULL_SCALE_V; }

static void tick(void *user_data) {
  chip_t *c = user_data;
  const float dt_s = TICK_US / 1e6f;
  bool pumping = pin_read(c->pump) == HIGH;

  // keep simulating in manual mode too
  c->moisture -= attr_read_float(c->attr_dry) / 60.0f * dt_s;
  if (pumping) c->moisture += attr_read_float(c->attr_wet_rate) * dt_s;
  if (c->moisture < 0) c->moisture = 0;
  if (c->moisture > 100) c->moisture = 100;

  uint32_t mode  = (uint32_t)(attr_read_float(c->attr_mode) + 0.5f);
  uint32_t fault = (uint32_t)(attr_read_float(c->attr_fault) + 0.5f);
  float m = (mode == 1) ? attr_read_float(c->attr_manual) : c->moisture;

  float raw = c->raw_dry - m / 100.0f * (float)(c->raw_dry - c->raw_wet);
  if (fault == 1) raw = 0;                         // broken wire
  if (fault == 2) raw = c->raw_dry + 50;           // sensor in air
  pin_dac_write(c->sig, raw_to_volts(raw));

  int shown = (int)m;
  if (shown != c->last_reported && mode == 0) {    // log when the whole % changes
    c->last_reported = shown;
    if (pumping) printf("soil: %d%% (pump running)\n", shown);
  }
}

void chip_init(void) {
  chip_t *c = calloc(1, sizeof(chip_t));
  c->sig  = pin_init("SIG", ANALOG);
  c->pump = pin_init("PUMP", INPUT);
  c->attr_mode     = attr_init_float("mode", 0);
  c->attr_manual   = attr_init_float("manualMoisture", 50);
  c->attr_dry      = attr_init_float("dryingRate", 3);
  c->attr_wet_rate = attr_init_float("pumpWetting", 4);
  c->attr_fault    = attr_init_float("sensorFault", 0);
  c->raw_dry = attr_read(attr_init("rawDry", 3000));
  c->raw_wet = attr_read(attr_init("rawWet", 1200));
  c->moisture = (float)attr_read(attr_init("startMoisture", 45));
  c->last_reported = -1;

  const timer_config_t cfg = { .user_data = c, .callback = tick };
  timer_t t = timer_init(&cfg);
  timer_start(t, TICK_US, true);
  printf("soil: start at %d%%\n", (int)(c->moisture + 0.5f));
  tick(c);
}
