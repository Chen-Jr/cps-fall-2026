// BH1750 custom chip for Wokwi. returns lux*1.2 at the default MTreg like the real one

#include "wokwi-api.h"
#include <stdio.h>
#include <stdlib.h>

#define DEFAULT_MTREG 69

typedef struct {
  uint32_t attr_lux;
  uint8_t  mode;
  uint8_t  mtreg;
  uint8_t  byte_index;    // 0 = MSB next, 1 = LSB next
  uint16_t latched;
} chip_t;

static uint16_t measure(chip_t *c) {
  float lux = attr_read_float(c->attr_lux);
  float counts = lux * 1.2f * ((float)c->mtreg / DEFAULT_MTREG);
  if (c->mode == 0x11 || c->mode == 0x21) counts *= 2.0f;        // high-resolution mode 2
  if (counts > 65535.0f) counts = 65535.0f;
  if (counts < 0.0f) counts = 0.0f;
  return (uint16_t)(counts + 0.5f);
}

static bool on_connect(void *user_data, uint32_t address, bool read) {
  chip_t *c = user_data;
  if (read) { c->latched = measure(c); c->byte_index = 0; }
  return true;
}

static uint8_t on_read(void *user_data) {
  chip_t *c = user_data;
  uint8_t b = (c->byte_index == 0) ? (c->latched >> 8) : (c->latched & 0xFF);
  c->byte_index++;
  return b;
}

static bool on_write(void *user_data, uint8_t op) {
  chip_t *c = user_data;
  if ((op & 0xF8) == 0x40)      c->mtreg = (c->mtreg & 0x1F) | ((op & 0x07) << 5);   // MTreg high bits
  else if ((op & 0xE0) == 0x60) c->mtreg = (c->mtreg & 0xE0) | (op & 0x1F);          // MTreg low bits
  else if (op == 0x10 || op == 0x11 || op == 0x13 ||
           op == 0x20 || op == 0x21 || op == 0x23) c->mode = op;
  // power down/on and reset: nothing to do
  return true;
}

static void on_disconnect(void *user_data) { (void)user_data; }

void chip_init(void) {
  chip_t *c = calloc(1, sizeof(chip_t));
  c->attr_lux = attr_init_float("lux", 800.0f);
  c->mtreg = DEFAULT_MTREG;
  c->mode = 0x20;
  uint32_t address = attr_read(attr_init("address", 0x23));   // 0x5C with ADDR high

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
  printf("BH1750 ready at 0x%02X\n", address);
}
