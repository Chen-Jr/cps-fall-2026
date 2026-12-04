/*
  Bench test sketch v1.1 - test the parts one at a time.
  Serial Monitor at 115200, line ending "Newline". Commands:

    s        I2C scan (INA219, BME280/BMP280, BH1750)
    m        moisture raw value every 1 s (dry air, then in a cup of water)
    f        float switch state for 20 s
    b        battery V and mA (INA219, + GPIO36 divider if there)
    i        current 5x per second for 10 s
    e        DHT11 + BH1750 (+ BME280) once
    p 2000   run pump for ms (default 2000, max 30000), shows peak mA
    c        pump calibration: runs 10 s, then type the mL
    w        wifi + MQTT check (uses secrets.h)
    x        everything off
    any key  stop

  Same pins as PlantCare.ino. GPIO25 stays on here.
  Libs: Adafruit BME280 (+ Unified Sensor, BusIO), BH1750 (claws).
*/

#include <Wire.h>
#include <WiFi.h>
#include <Adafruit_BME280.h>
#include <BH1750.h>

#if __has_include("secrets.h")
#include "secrets.h"
#define HAVE_SECRETS 1
#else
#define HAVE_SECRETS 0
#endif

constexpr int PIN_MOIST = 34, PIN_BATT = 36, PIN_FLOAT = 27, PIN_SENSOR_PWR = 25;
constexpr int PIN_PUMP = 26, PIN_PERI = 32, PIN_LIGHT = 13, PIN_PROBE_PWR = 33;
#if defined(ARDUINO_LOLIN32_LITE)
constexpr int PIN_SDA = 19, PIN_SCL = 23;
#else
constexpr int PIN_SDA = 21, PIN_SCL = 22;
#endif
constexpr int PIN_DHT = 14;
#ifndef DHT_TYPE
#define DHT_TYPE 11
#endif
constexpr uint32_t PUMP_MAX_MS = 30000;
constexpr uint8_t  INA_ADDR = 0x40;
constexpr float    INA_SHUNT_OHM = 0.1f;

Adafruit_BME280 bme;
BH1750 lightMeter(0x23);
bool inaOk = false;

// helpers
void allOff() {
  digitalWrite(PIN_PUMP, LOW);
  digitalWrite(PIN_PERI, LOW);
  digitalWrite(PIN_LIGHT, LOW);
  digitalWrite(PIN_PROBE_PWR, LOW);
}

bool keyPressed() {
  if (!Serial.available()) return false;
  while (Serial.available()) Serial.read();
  return true;
}

bool i2cPresent(uint8_t a) { Wire.beginTransmission(a); return Wire.endTransmission() == 0; }

uint8_t readReg8(uint8_t addr, uint8_t reg) {
  Wire.beginTransmission(addr); Wire.write(reg);
  if (Wire.endTransmission(false) != 0) return 0xFF;
  if (Wire.requestFrom(addr, (uint8_t)1) != 1) return 0xFF;
  return Wire.read();
}

bool inaRead(uint8_t reg, uint16_t& v) {
  Wire.beginTransmission(INA_ADDR); Wire.write(reg);
  if (Wire.endTransmission(false) != 0) return false;
  if (Wire.requestFrom(INA_ADDR, (uint8_t)2) != 2) return false;
  v = (Wire.read() << 8); v |= Wire.read();
  return true;
}

bool inaWrite(uint8_t reg, uint16_t v) {
  Wire.beginTransmission(INA_ADDR); Wire.write(reg); Wire.write(v >> 8); Wire.write(v & 0xFF);
  return Wire.endTransmission() == 0;
}

bool inaSample(float& volts, float& ma) {
  uint16_t s, b;
  if (!inaOk || !inaRead(0x01, s) || !inaRead(0x02, b)) return false;
  ma = int16_t(s) * 0.01f / INA_SHUNT_OHM;
  volts = (b >> 3) * 0.004f;
  return true;
}

int adcAvg(int pin, int n = 32) { long sum = 0; for (int i = 0; i < n; i++) { sum += analogRead(pin); delay(1); } return sum / n; }

// same DHT code as PlantCare.ino
static portMUX_TYPE dhtMux = portMUX_INITIALIZER_UNLOCKED;
static int32_t dhtWhile(int level, uint32_t maxUs) {
  uint32_t t0 = micros();
  while (digitalRead(PIN_DHT) == level) if (micros() - t0 > maxUs) return -1;
  return micros() - t0;
}
int dhtRead(float& t, float& rh) {    // 0 ok, 1 no reply, 2 checksum
  uint8_t d[5] = {0, 0, 0, 0, 0};
  pinMode(PIN_DHT, OUTPUT); digitalWrite(PIN_DHT, LOW);
  delay(DHT_TYPE == 11 ? 20 : 2);
  bool ok = true;
  pinMode(PIN_DHT, INPUT_PULLUP);
  portENTER_CRITICAL(&dhtMux);
  if (dhtWhile(HIGH, 100) < 0 || dhtWhile(LOW, 120) < 0 || dhtWhile(HIGH, 120) < 0) ok = false;
  for (int i = 0; ok && i < 40; i++) {
    if (dhtWhile(LOW, 100) < 0) { ok = false; break; }
    int32_t high = dhtWhile(HIGH, 120);
    if (high < 0) { ok = false; break; }
    d[i / 8] = (d[i / 8] << 1) | (high > 45 ? 1 : 0);
  }
  portEXIT_CRITICAL(&dhtMux);
  if (!ok) return 1;
  if (uint8_t(d[0] + d[1] + d[2] + d[3]) != d[4]) return 2;
  if (DHT_TYPE == 11) { rh = d[0] + d[1] * 0.1f; t = d[2] + (d[3] & 0x7F) * 0.1f; if (d[3] & 0x80) t = -t; }
  else { rh = ((d[0] << 8) | d[1]) * 0.1f; t = (((d[2] & 0x7F) << 8) | d[3]) * 0.1f; if (d[2] & 0x80) t = -t; }
  return 0;
}

// tests
void cmdScan() {
  Serial.println("I2C scan (SDA " + String(PIN_SDA) + ", SCL " + String(PIN_SCL) + "):");
  int found = 0;
  for (uint8_t a = 1; a < 127; a++) {
    if (!i2cPresent(a)) continue;
    found++;
    String name = "unknown";
    if (a == 0x40) name = "INA219 (battery monitor)";
    else if (a >= 0x41 && a <= 0x4F) name = "INA219 with address jumpers set (firmware expects 0x40)";
    else if (a == 0x76 || a == 0x77) {
      uint8_t id = readReg8(a, 0xD0);
      name = id == 0x60 ? "BME280 (temp + humidity + pressure)" :
             id == 0x58 ? "BMP280 - NO humidity. The firmware needs a BME280 for humidity" :
             "0x76/77 device, chip ID 0x" + String(id, HEX);
    }
    else if (a == 0x23 || a == 0x5C) name = "BH1750 (light)";
    Serial.printf("  0x%02X  %s\n", a, name.c_str());
  }
  if (!found) Serial.println("  nothing found: check 3V3/GND (the INA219 is on 3V3), SDA/SCL not swapped");
  inaOk = i2cPresent(INA_ADDR);
}

void cmdMoisture() {
  Serial.println("Moisture raw (any key stops). Record: sensor in dry air = raw_dry, in a cup of water");
  Serial.println("up to the line = raw_wet. Typical: dry ~2800-3200, wet ~1100-1500.");
  int lo = 4095, hi = 0;
  for (int i = 0; i < 600 && !keyPressed(); i++) {
    int r = adcAvg(PIN_MOIST);
    lo = min(lo, r); hi = max(hi, r);
    Serial.printf("  raw %4d  (%4u mV)   min %4d  max %4d%s\n", r, analogReadMilliVolts(PIN_MOIST), lo, hi,
                  r < 100 ? "   <- near 0: AOUT not connected or sensor unpowered" :
                  r > 4000 ? "   <- near max: check sensor power on GPIO25" : "");
    delay(1000);
  }
}

void cmdFloat() {
  Serial.println("Float switch on GPIO27 for 20 s (any key stops). Lift the float, then let it drop.");
  int last = -1;
  uint32_t t0 = millis();
  while (millis() - t0 < 20000 && !keyPressed()) {
    int v = digitalRead(PIN_FLOAT);
    if (v != last) {
      Serial.printf("  GPIO27 = %s  -> firmware reads this as %s\n", v ? "HIGH (open)" : "LOW (closed)",
                    v == LOW ? "WATER OK" : "EMPTY");
      last = v;
    }
    delay(20);
  }
  Serial.println("  If 'WATER OK' shows when the reservoir is empty, flip the float on its stem,");
  Serial.println("  or change FLOAT_WATER_OK to HIGH in PlantCare.ino.");
}

void cmdBattery() {
  float v, ma;
  if (inaSample(v, ma))
    Serial.printf("  INA219: %.3f V, %.1f mA (%s)\n", v, ma, ma >= 0 ? "battery discharging" : "battery charging");
  else Serial.println("  INA219 not found at 0x40 (run 's')");
  uint32_t mv = analogReadMilliVolts(PIN_BATT) * 2;
  if (mv > 500) Serial.printf("  GPIO36 divider: %.3f V\n", mv / 1000.0f);
  else Serial.println("  GPIO36 divider: not fitted (fine if the INA219 is)");
  Serial.println("  Healthy 18650: 3.6-4.2 V. Firmware: below 3.40 V no pumping, below 3.20 V no Wi-Fi.");
}

void cmdIna() {
  if (!inaOk) { Serial.println("  INA219 not found (run 's')"); return; }
  Serial.println("INA219 every 200 ms for 10 s (any key stops):");
  float mx = -1e9, mn = 1e9, sum = 0; int n = 0;
  uint32_t t0 = millis();
  while (millis() - t0 < 10000 && !keyPressed()) {
    float v, ma;
    if (inaSample(v, ma)) {
      Serial.printf("  %5u ms  %.3f V  %7.1f mA\n", (unsigned)(millis() - t0), v, ma);
      mx = max(mx, ma); mn = min(mn, ma); sum += ma; n++;
    }
    delay(200);
  }
  if (n) Serial.printf("  min %.1f  avg %.1f  max %.1f mA\n", mn, sum / n, mx);
}

void cmdEnv() {
  uint8_t a = i2cPresent(0x76) ? 0x76 : (i2cPresent(0x77) ? 0x77 : 0);
  if (a && bme.begin(a) && bme.sensorID() == 0x60)
    Serial.printf("  BME280: %.1f C, %.0f %%RH, %.1f hPa\n", bme.readTemperature(), bme.readHumidity(),
                  bme.readPressure() / 100.0f);
  else Serial.println("  BME280: not found (optional)");
  float t, h;
  int r = dhtRead(t, h);
  if (r == 0) Serial.printf("  DHT%d on GPIO14: %.1f C, %.0f %%RH\n", DHT_TYPE, t, h);
  else Serial.printf("  DHT%d on GPIO14: %s\n", DHT_TYPE, r == 1 ? "no answer - check data on GPIO14, VCC on 3V3, a 10k pull-up"
                                                              : "bad checksum - loose wire or long cable; try again");
  if (i2cPresent(0x23) && lightMeter.begin(BH1750::ONE_TIME_HIGH_RES_MODE)) {
    delay(180);
    Serial.printf("  BH1750: %.0f lux\n", lightMeter.readLightLevel());
  } else Serial.println("  BH1750: not found (optional)");
}

// returns ms the pump really ran
uint32_t pumpRun(uint32_t ms) {
  if (ms > PUMP_MAX_MS) { Serial.printf("  limited to %u ms\n", PUMP_MAX_MS); ms = PUMP_MAX_MS; }
  if (digitalRead(PIN_FLOAT) != LOW)
    Serial.println("  WARNING: float switch says EMPTY. Running anyway (bench test). Never run the pump dry for long.");
  float peak = 0, v, ma, vmin = 99;
  float v0 = NAN, ma0 = NAN;
  if (inaSample(v, ma)) { v0 = v; ma0 = ma; }
  Serial.printf("  pump ON for %u ms (any key stops)\n", ms);
  uint32_t t0 = millis();
  digitalWrite(PIN_PUMP, HIGH);
  while (millis() - t0 < ms) {
    if (keyPressed()) break;
    if (inaSample(v, ma)) { peak = max(peak, ma); vmin = min(vmin, v); }
    delay(20);
  }
  digitalWrite(PIN_PUMP, LOW);
  uint32_t ran = millis() - t0;
  Serial.printf("  pump OFF after %u ms\n", ran);
  if (!isnan(v0)) {
    Serial.printf("  before: %.3f V %.0f mA   during: peak %.0f mA, battery dipped to %.3f V\n", v0, ma0, peak, vmin);
    if (v0 - vmin > 0.3f) Serial.println("  Large dip: check the battery wiring and add the 470 uF capacitor across the pump supply.");
  }
  return ran;
}

void cmdPump(String arg) {
  arg.trim();
  long req = arg.length() ? arg.toInt() : 2000;
  uint32_t ms = req > 0 ? (uint32_t)req : 2000;      // bad value -> default
  pumpRun(ms);
}

void cmdCalibrate() {
  Serial.println("Pump calibration: put the outlet tube in an empty measuring cup, the pump in water.");
  Serial.println("Press Enter to run the pump for 10 s.");
  while (!Serial.available()) delay(10);
  while (Serial.available()) Serial.read();
  uint32_t ran = pumpRun(10000);
  Serial.println("Type how many mL are in the cup, then Enter:");
  while (!Serial.available()) delay(10);
  float ml = Serial.readStringUntil('\n').toFloat();
  if (ml <= 0 || ran < 1000) { Serial.println("  cancelled"); return; }
  float rate = ml / (ran / 1000.0f);
  Serial.printf("  %.0f mL in %.1f s = %.1f mL/s\n", ml, ran / 1000.0f, rate);
  Serial.printf("  A 2 s pulse gives about %.0f mL. Send this on plants/<id>/config (Settings page):\n", rate * 2);
  Serial.printf("  {\"pump_ml_s\": %.1f}\n", rate);
  Serial.println("  Repeat 3 times and use the average; the rate drops as the battery runs down.");
}

void cmdWifi() {
#if HAVE_SECRETS
  Serial.printf("  connecting to '%s'...\n", WIFI_SSID);
  uint32_t t0 = millis();
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < 15000) delay(100);
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("  FAILED. Check the name/password, that it's 2.4 GHz, and that it isn't eduroam-style (username login).");
  } else {
    Serial.printf("  connected in %u ms, IP %s, signal %d dBm, channel %d\n", (unsigned)(millis() - t0),
                  WiFi.localIP().toString().c_str(), WiFi.RSSI(), WiFi.channel());
    Serial.printf("  Tip: put WIFI_CHANNEL %d in secrets.h to skip the scan.\n", WiFi.channel());
    WiFiClient c;
    t0 = millis();
    if (c.connect(MQTT_HOST, MQTT_PORT)) {
      Serial.printf("  MQTT broker %s:%d reachable (%u ms)\n", MQTT_HOST, MQTT_PORT, (unsigned)(millis() - t0));
      c.stop();
    } else {
      Serial.printf("  MQTT broker %s:%d NOT reachable: is Node-RED running, the IP right, the firewall open for port %d?\n",
                    MQTT_HOST, MQTT_PORT, MQTT_PORT);
    }
  }
  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);
#else
  Serial.println("  no secrets.h next to this sketch: copy it from the PlantCare folder");
#endif
}

void help() {
  Serial.println("\n=== Smart Plant Care bench test ===");
  Serial.println(" s  I2C scan        m  moisture raw     f  float switch    b  battery");
  Serial.println(" i  INA219 stream   e  air sensors      p <ms>  pump pulse c  pump calibration");
  Serial.println(" w  Wi-Fi + broker  x  all off          h  this menu");
}

// main
void setup() {
  pinMode(PIN_PUMP, OUTPUT); pinMode(PIN_PERI, OUTPUT); pinMode(PIN_LIGHT, OUTPUT); pinMode(PIN_PROBE_PWR, OUTPUT);
  allOff();
  pinMode(PIN_SENSOR_PWR, OUTPUT); digitalWrite(PIN_SENSOR_PWR, HIGH);
  pinMode(PIN_FLOAT, INPUT_PULLUP);
  analogReadResolution(12);
  analogSetPinAttenuation(PIN_MOIST, ADC_11db);
  analogSetPinAttenuation(PIN_BATT, ADC_11db);
  Serial.begin(115200);
  delay(300);
  Wire.begin(PIN_SDA, PIN_SCL);
  inaOk = i2cPresent(INA_ADDR) && inaWrite(0x00, 0x399F);
  help();
  cmdScan();
}

void loop() {
  if (!Serial.available()) { delay(10); return; }
  String line = Serial.readStringUntil('\n');
  line.trim();
  if (!line.length()) return;
  char c = tolower(line[0]);
  String arg = line.substring(1);
  Serial.printf("\n> %s\n", line.c_str());
  switch (c) {
    case 's': cmdScan(); break;
    case 'm': cmdMoisture(); break;
    case 'f': cmdFloat(); break;
    case 'b': cmdBattery(); break;
    case 'i': cmdIna(); break;
    case 'e': cmdEnv(); break;
    case 'p': cmdPump(arg); break;
    case 'c': cmdCalibrate(); break;
    case 'w': cmdWifi(); break;
    case 'x': allOff(); Serial.println("  all outputs off"); break;
    default:  help();
  }
  allOff();
}
