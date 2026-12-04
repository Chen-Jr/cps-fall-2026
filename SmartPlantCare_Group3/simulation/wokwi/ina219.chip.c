// INA219 chip (0x40). bus V = battery slider, current = idle + pump current while PUMP is high.
// power-down mode reads 0

#include "wokwi-api.h"
#include <stdio.h>
#include <stdlib.h>

#define SHUNT_OHM 0.1f

typedef struct {
  uint32_t attr_bus_v, attr_idle_ma, attr_pump_ma;
  pin_t    pump;
  uint8_t  ptr;
  uint8_t  wcount;
  uint8_t  whi;
  uint8_t  rcount;
  uint16_t config;
  uint16_t calibration;
  uint16_t latched;
} chip_t;

static uint16_t reg_value(chip_t *c, uint8_t reg) {
  bool off = (c->config & 0x0007) == 0;
  float ma = attr_read_float(c->attr_idle_ma);
  if (pin_read(c->pump)) ma += attr_read_float(c->attr_pump_ma);
  if (off) ma = 0;
  switch (reg) {
    case 0x00: return c->config;
    case 0x01: {                                    // shunt, 10 uV/bit
      float raw = ma / 1000.0f * SHUNT_OHM / 10e-6f;
      if (raw > 32000) raw = 32000;
      if (raw < -32000) raw = -32000;
      return (uint16_t)(int16_t)(raw + (raw >= 0 ? 0.5f : -0.5f));
    }
    case 0x02: {                                    // bus, 4 mV/bit in bits 15:3
      float v = attr_read_float(c->attr_bus_v);
      uint16_t raw = (uint16_t)(v / 0.004f + 0.5f);
      return (uint16_t)(raw << 3) | 0x0002;
    }
    case 0x05: return c->calibration;
    default:   return 0;                            // not used
  }
}

static bool on_connect(void *user_data, uint32_t address, bool read) {
  chip_t *c = user_data;
  (void)address;
  if (read) { c->latched = reg_value(c, c->ptr); c->rcount = 0; }
  else c->wcount = 0;
  return true;
}

static uint8_t on_read(void *user_data) {
  chip_t *c = user_data;
  uint8_t b = (c->rcount == 0) ? (c->latched >> 8) : (c->latched & 0xFF);
  c->rcount++;
  return b;
}

static bool on_write(void *user_data, uint8_t data) {
  chip_t *c = user_data;
  if (c->wcount == 0) c->ptr = data;
  else if (c->wcount == 1) c->whi = data;
  else if (c->wcount == 2) {
    uint16_t v = ((uint16_t)c->whi << 8) | data;
    if (c->ptr == 0x00) {
      if (v & 0x8000) c->config = 0x399F;           // reset bit
      else c->config = v;
    } else if (c->ptr == 0x05) c->calibration = v;
  }
  c->wcount++;
  return true;
}

static void on_disconnect(void *user_data) { (void)user_data; }

void chip_init(void) {
  chip_t *c = calloc(1, sizeof(chip_t));
  c->attr_bus_v   = attr_init_float("busVoltage", 3.90f);
  c->attr_idle_ma = attr_init_float("idleCurrent", 60.0f);
  c->attr_pump_ma = attr_init_float("pumpCurrent", 350.0f);
  c->pump = pin_init("PUMP", INPUT);
  c->config = 0x399F;
  uint32_t address = attr_read(attr_init("address", 0x40));

  const i2c_config_t i2c = {
    .user_data = c,
    .address = address,
    .scl = pin_init("SCL", INPUT),
    .sda = pin_init("SDA", INPUT),
    .connect = on_connect,
    .read = on_read,
    .write = on_write,
    .disconnect = on_disconnect,
  };
  i2c_init(&i2c);
  printf("INA219 ready at 0x%02X\n", address);
}
