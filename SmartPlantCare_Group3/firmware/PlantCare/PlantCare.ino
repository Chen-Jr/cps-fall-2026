/*
  Smart Plant Care - ESP32 firmware v0.4.5 (SEP 769 group 3)

  ESP32 DevKit V1, PLANT_ID "pot01"
  Power: 18650 -> DW01 -> 2 A fuse -> INA219 -> BAT+. DKARDU boost set to 5.00 V into VIN
  (don't plug the ESP32's USB in at the same time). Anker panel into the DKARDU USB-C,
  lid panel through a 1N5819 into IN+/IN-.
  Pump runs off the cell through an IRLZ44N (low side) with a 1N5819 across it.
  Sensors: capacitive moisture, float switch, DHT11. BH1750/BME280 optional (found at boot).

  Wakes every 15 min (20 s in Wokwi): pumps off, read, battery check, water, MQTT, sleep.

  Board: "ESP32 Dev Module". Libs: Adafruit BME280 + Unified Sensor + BusIO, BH1750 (claws),
  PubSubClient, ArduinoJson 7.

  Pins:
    34  moisture AOUT
    36  battery divider 100k/100k (only if no INA219)
    21/22  I2C: INA219 0x40, BME280 0x76/0x77, BH1750 0x23/0x5C
    27  float switch to GND, INPUT_PULLUP
    14  DHT11 data, 10k pull-up. DHT on 3V3 not GPIO25 (needs ~1 s after power up)
    25  moisture sensor power (HIGH = on). I2C stuff stays on 3V3, otherwise it leaks
        through SDA/SCL when unpowered
    26  pump gate, HIGH = on (220R series, 100k pull-down)
    32  nutrient pump (HAS_DOSING_PUMP)
    16/17/4, 33  RS485 soil probe (HAS_SOIL_PROBE)
    13  grow light

  Feature switches go in secrets.h, see secrets.example.h
*/

#include "secrets.h"

#ifndef SIMULATION
#define SIMULATION 0         // 1 = Wokwi
#endif
#ifndef SIM_DEEP_SLEEP
#define SIM_DEEP_SLEEP 0     // 1 = use real deep sleep in Wokwi too
#endif
#ifndef WIFI_CHANNEL
#define WIFI_CHANNEL 0       // 0 = scan; Wokwi-GUEST is on channel 6
#endif
#ifndef HAS_SOIL_PROBE
#define HAS_SOIL_PROBE 0     // RS485 EC/NPK probe fitted
#endif
#ifndef DHT_TYPE
#define DHT_TYPE 11          // 11 or 22 (Wokwi only has the DHT22)
#endif
#ifndef ALLOW_SIM_BATT
#define ALLOW_SIM_BATT 0     // bench unit only: lets cmd set a fake battery voltage
#endif
#ifndef HAS_DOSING_PUMP
#define HAS_DOSING_PUMP 0    // peristaltic nutrient pump fitted
#endif

#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <Wire.h>
#include <Preferences.h>
#include <time.h>
#include <Adafruit_BME280.h>
#include <BH1750.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>
#include "driver/gpio.h"
#include "esp_sleep.h"
#include "esp_system.h"

#define USE_DEEP_SLEEP (!SIMULATION || SIM_DEEP_SLEEP)

// pins
constexpr int PIN_MOIST      = 34;
constexpr int PIN_BATT       = 36;
#if defined(ARDUINO_LOLIN32_LITE)
constexpr int PIN_SDA        = 19;   // LOLIN32 Lite has no GPIO21, LED is on 22
constexpr int PIN_SCL        = 23;
#else
constexpr int PIN_SDA        = 21;
constexpr int PIN_SCL        = 22;
#endif
constexpr int PIN_RS485_RX   = 16;
constexpr int PIN_RS485_TX   = 17;
constexpr int PIN_RS485_DE   = 4;
constexpr int PIN_FLOAT      = 27;
constexpr int PIN_SENSOR_PWR = 25;
constexpr int PIN_PROBE_PWR  = 33;
constexpr int PIN_PUMP       = 26;
constexpr int PIN_PERI       = 32;
constexpr int PIN_LIGHT      = 13;
constexpr int PIN_DHT        = 14;

constexpr int SENSOR_PWR_ON  = HIGH;
constexpr int SENSOR_PWR_OFF = LOW;
constexpr int FLOAT_WATER_OK = LOW;    // check with bench test 'f'

// constants
const char*   FW_VERSION      = "0.4.5";
const char*   TZ_INFO         = "EST5EDT,M3.2.0,M11.1.0";   // Toronto
constexpr float BATT_LOW_V    = 3.40;    // no pumps under this, sleep 1 h
constexpr float BATT_CRIT_V   = 3.20;    // no wifi either, sleep 6 h
constexpr float BATT_MIN_VALID_V = 2.5;  // lower than this = bad reading
#if SIMULATION
constexpr uint32_t LOW_BATT_SLEEP_S  = 60;
constexpr uint32_t CRIT_BATT_SLEEP_S = 120;
#else
constexpr uint32_t LOW_BATT_SLEEP_S  = 3600;
constexpr uint32_t CRIT_BATT_SLEEP_S = 6 * 3600;
#endif
constexpr uint32_t PUMP_MAX_MS = 30000;  // max for one pump run
constexpr float MIN_RISE_PCT  = 3.0;     // % rise needed after max pulses, else no_rise
constexpr int   MOIST_MARGIN  = 300;     // this far past the calibration = sensor fault
constexpr uint32_t MOIST_SETTLE_MS = 300; // after powering the sensor on
constexpr int   BUF_RECORDS   = 160;     // 40 h at 15 min (~3 KB RTC)
constexpr int   BUF_FLUSH_MAX = 40;      // per wake
#if SIMULATION
constexpr uint32_t SIM_WAKE_S = 20;
#endif
constexpr bool     PROBE_PRESENT    = HAS_SOIL_PROBE && !SIMULATION;
constexpr uint32_t PROBE_INTERVAL_S = 3600;
constexpr uint32_t PROBE_WARMUP_MS  = 2000;

// JXCT style probe registers (some 3-in-1 probes use 0x0000-0x0002)
constexpr uint8_t  PROBE_ADDR      = 0x01;
constexpr uint32_t PROBE_BAUD      = 4800;
constexpr uint16_t REG_SOIL_MOIST  = 0x0012;
constexpr uint16_t REG_SOIL_PH     = 0x0006;
constexpr uint16_t REG_N           = 0x001E;
constexpr bool     PROBE_HAS_NPK   = true;

// INA219, no library, 0.1 ohm shunt
constexpr uint8_t  INA_ADDR        = 0x40;
constexpr float    INA_SHUNT_OHM   = 0.1f;
constexpr uint16_t INA_CFG_RUN     = 0x399F;  // 32V, 320mV range, 12 bit, continuous
constexpr uint16_t INA_CFG_OFF     = 0x3998;  // power-down

// settings (saved in flash, changed over MQTT)
struct Settings {
  float moistLow        = 35;     // %
  float moistTarget     = 55;     // % to stop at
  int   confirmReads    = 3;      // dry reads in a row before watering
  int   moistRawDry     = 3000;   // raw in air (bench 'm')
  int   moistRawWet     = 1200;   // raw in water
  int   maxPulses       = 4;      // per wake
#if SIMULATION
  int   pulseMs         = 3000;
  int   soakMs          = 5000;
  float pumpMlPerS      = 2.0;
  float dailyCapMl      = 36;     // 6 pulses
  int   lockoutS        = 60;
#else
  int   pulseMs         = 2000;   // ~40 mL
  int   soakMs          = 60000;  // between pulses
  float pumpMlPerS      = 20.0;   // spec says 20-27, measure with bench 'c'
  float dailyCapMl      = 400;
  int   lockoutS        = 1800;   // 30 min, longer than the 15 min wake so it skips one wake
#endif
  float doseMl          = 5;
  float periMlPerS      = 0.5;
  int   doseIntervalDays= 14;
  float ecMax           = 1500;
  bool  growLightPresent= false;
  float luxKhTarget     = 40;
  int   lightStartHour  = 16;
  int   lightEndHour    = 22;
  int   sleepMin        = 15;
  bool  bufferOn        = false;  // keep unsent readings in RTC
} cfg;

Preferences prefs;
void applyLimits();
RTC_DATA_ATTR bool pulseClamped = false;   // a pulse over 30 s was asked for, alert at the next wake

void loadSettings() {
  prefs.begin("plant", true);
  cfg.moistLow         = prefs.getFloat("mLow",   cfg.moistLow);
  cfg.moistTarget      = prefs.getFloat("mTgt",   cfg.moistTarget);
  cfg.confirmReads     = prefs.getInt  ("conf",   cfg.confirmReads);
  cfg.moistRawDry      = prefs.getInt  ("rawDry", cfg.moistRawDry);
  cfg.moistRawWet      = prefs.getInt  ("rawWet", cfg.moistRawWet);
  cfg.pulseMs          = prefs.getInt  ("pulse",  cfg.pulseMs);
  cfg.maxPulses        = prefs.getInt  ("maxP",   cfg.maxPulses);
  cfg.soakMs           = prefs.getInt  ("soak",   cfg.soakMs);
  cfg.pumpMlPerS       = prefs.getFloat("pRate",  cfg.pumpMlPerS);
  cfg.dailyCapMl       = prefs.getFloat("cap",    cfg.dailyCapMl);
  cfg.lockoutS         = prefs.getInt  ("lock",   cfg.lockoutS);
  cfg.doseMl           = prefs.getFloat("dose",   cfg.doseMl);
  cfg.periMlPerS       = prefs.getFloat("dRate",  cfg.periMlPerS);
  cfg.doseIntervalDays = prefs.getInt  ("dDays",  cfg.doseIntervalDays);
  cfg.ecMax            = prefs.getFloat("ecMax",  cfg.ecMax);
  cfg.growLightPresent = prefs.getBool ("light",  cfg.growLightPresent);
  cfg.luxKhTarget      = prefs.getFloat("luxT",   cfg.luxKhTarget);
  cfg.lightStartHour   = prefs.getInt  ("lOn",    cfg.lightStartHour);
  cfg.lightEndHour     = prefs.getInt  ("lOff",   cfg.lightEndHour);
  cfg.sleepMin         = prefs.getInt  ("sleep",  cfg.sleepMin);
  cfg.bufferOn         = prefs.getBool ("buf",    cfg.bufferOn);
  prefs.end();
  applyLimits();
}

// same limits as the dashboard form. daily cap 0 = watering off
void applyLimits() {
  cfg.moistLow     = constrain(cfg.moistLow, 0.0f, 100.0f);
  cfg.moistTarget  = constrain(cfg.moistTarget, 0.0f, 100.0f);
  cfg.confirmReads = constrain(cfg.confirmReads, 1, 10);
  cfg.moistRawDry  = constrain(cfg.moistRawDry, 500, 4095);
  cfg.moistRawWet  = constrain(cfg.moistRawWet, 0, 4095);
  if (cfg.pulseMs > (int)PUMP_MAX_MS) pulseClamped = true;
  cfg.pulseMs      = constrain(cfg.pulseMs, 200, (int)PUMP_MAX_MS);
  cfg.maxPulses    = constrain(cfg.maxPulses, 1, 10);
  cfg.soakMs       = constrain(cfg.soakMs, 0, 600000);
  cfg.pumpMlPerS   = constrain(cfg.pumpMlPerS, 0.5f, 100.0f);
  cfg.dailyCapMl   = constrain(cfg.dailyCapMl, 0.0f, 5000.0f);
  cfg.lockoutS     = constrain(cfg.lockoutS, 0, 7200);
  cfg.sleepMin     = constrain(cfg.sleepMin, 1, 120);
}

void saveSettings() {
  prefs.begin("plant", false);
  prefs.putFloat("mLow",   cfg.moistLow);
  prefs.putFloat("mTgt",   cfg.moistTarget);
  prefs.putInt  ("conf",   cfg.confirmReads);
  prefs.putInt  ("rawDry", cfg.moistRawDry);
  prefs.putInt  ("rawWet", cfg.moistRawWet);
  prefs.putInt  ("pulse",  cfg.pulseMs);
  prefs.putInt  ("maxP",   cfg.maxPulses);
  prefs.putInt  ("soak",   cfg.soakMs);
  prefs.putFloat("pRate",  cfg.pumpMlPerS);
  prefs.putFloat("cap",    cfg.dailyCapMl);
  prefs.putInt  ("lock",   cfg.lockoutS);
  prefs.putFloat("dose",   cfg.doseMl);
  prefs.putFloat("dRate",  cfg.periMlPerS);
  prefs.putInt  ("dDays",  cfg.doseIntervalDays);
  prefs.putFloat("ecMax",  cfg.ecMax);
  prefs.putBool ("light",  cfg.growLightPresent);
  prefs.putFloat("luxT",   cfg.luxKhTarget);
  prefs.putInt  ("lOn",    cfg.lightStartHour);
  prefs.putInt  ("lOff",   cfg.lightEndHour);
  prefs.putInt  ("sleep",  cfg.sleepMin);
  prefs.putBool ("buf",    cfg.bufferOn);
  prefs.end();
}

uint32_t wakeIntervalS() {
#if SIMULATION
  return SIM_WAKE_S;
#else
  return (uint32_t)cfg.sleepMin * 60;
#endif
}

// RTC (kept through deep sleep)
RTC_DATA_ATTR uint32_t bootCount      = 0;
RTC_DATA_ATTR uint32_t cycleCount     = 0;
RTC_DATA_ATTR int      lastYday       = -1;
RTC_DATA_ATTR float    waterMlToday   = 0;
RTC_DATA_ATTR float    luxKhToday     = 0;
RTC_DATA_ATTR time_t   lastWaterTs    = 0;
RTC_DATA_ATTR time_t   lastDoseTs     = 0;
RTC_DATA_ATTR time_t   lastProbeTs    = 0;
RTC_DATA_ATTR bool     faultNoRise    = false;
RTC_DATA_ATTR bool     lightOn        = false;
RTC_DATA_ATTR uint8_t  dryStreak      = 0;
RTC_DATA_ATTR uint32_t lockoutLeftS   = 0;
RTC_DATA_ATTR uint32_t lastSleepS     = 0;
RTC_DATA_ATTR uint8_t  seenMask       = 0;   // optional sensors seen before
RTC_DATA_ATTR uint32_t prevAwakeMs    = 0;   // last wake's power numbers
RTC_DATA_ATTR float    prevAwakeMaAvg = NAN;
RTC_DATA_ATTR float    prevAwakeMaMax = NAN;
RTC_DATA_ATTR float    prevAwakeMah   = NAN;
RTC_DATA_ATTR uint32_t prevLightSleepMs = 0;   // soak time, not measured
RTC_DATA_ATTR float    unsentWaterMl  = 0;   // since last publish that worked
RTC_DATA_ATTR uint32_t unsentPumpMs   = 0;
RTC_DATA_ATTR float    simBattV       = 0;

// offline buffer, oldest sent first
struct BufRec {
  uint32_t ts;
  uint16_t moistRaw;
  uint16_t battMv;
  int16_t  airT10;        // 0.1 C, INT16_MIN if none
  uint8_t  airRh;         // 255 if none
  uint8_t  flags;         // bit0 reservoir ok, bit1 moisture ok
  uint16_t waterMl;
  uint16_t pumpMs10;      // 10 ms units
  uint16_t lux;           // 0xFFFF if none
};
RTC_DATA_ATTR BufRec   bufRecs[BUF_RECORDS];
RTC_DATA_ATTR uint16_t bufHead = 0, bufCount = 0;
RTC_DATA_ATTR uint32_t bufDropped = 0;
RTC_DATA_ATTR float    lastEc = -1, lastPh = -1, lastSoilT = NAN, lastSoilM = -1;
RTC_DATA_ATTR int      lastN = -1, lastP = -1, lastK = -1;

// RTC is lost on any reset that isn't a deep sleep wake (power cut, EN, brownout, crash),
// so the day's water total and the no_rise latch also go in flash.
const char* bootReason = "";

void saveGuard() {
  prefs.begin("guard", false);
  prefs.putInt  ("day", lastYday);
  prefs.putFloat("wml", waterMlToday);
  prefs.putBool ("nr",  faultNoRise);
  prefs.end();
}

void restoreGuard() {
  prefs.begin("guard", true);
  lastYday     = prefs.getInt  ("day", lastYday);
  waterMlToday = prefs.getFloat("wml", waterMlToday);
  faultNoRise  = prefs.getBool ("nr",  faultNoRise);
  prefs.end();
  lockoutLeftS = cfg.lockoutS;   // don't know when we last watered
  Serial.printf("[BOOT] guard restored after %s reset: %.0f mL today (day %d), no_rise %s, lockout %d s\n",
                bootReason, waterMlToday, lastYday, faultNoRise ? "SET" : "clear", cfg.lockoutS);
}

constexpr uint8_t SEEN_BME = 1, SEEN_BH = 2, SEEN_INA = 4, SEEN_DHT = 8;

// per wake data
struct Readings {
  float battV = NAN;
  bool  battValid = false;
  const char* battSrc = "none";
  float battMa = NAN;          // mA, + = discharging
  int   moistRaw = 0;
  float moistPct = NAN;
  bool  moistValid = false;
  float airT = NAN, airRh = NAN, airHpa = NAN;
  bool  bmeOk = false, bhOk = false, inaOk = false, dhtOk = false;
  float lux = NAN;
  bool  reservoirOk = false;
  bool  probeReadNow = false;
} rd;

float    wateredThisWakeMl = 0;
uint32_t pumpMsThisWake    = 0;
uint32_t sensorPwrOnMs     = 0;
float    dosedThisWakeMl   = 0;
bool     pumpsInhibited    = false;
String   pendingBootAlert  = "";
bool     guardRestoreNeeded = false;
String   alerts[8];
int      alertCount = 0;
uint32_t cycleStartMs = 0;
bool     gotConfig = false;

struct PowerStats {
  uint32_t n = 0;
  double   maMs = 0;       // mA*ms
  uint32_t measMs = 0;
  float    maxMa = NAN;
  uint32_t lastMs = 0;
  uint32_t lightMs = 0;    // light sleep, not measured
} pw;

void addAlert(const String& a) {
  for (int i = 0; i < alertCount; i++) if (alerts[i] == a) return;
  if (alertCount < 8) alerts[alertCount++] = a;
  Serial.printf("[ALERT] %s\n", a.c_str());
}

Adafruit_BME280 bme;
BH1750 lightMeter(0x23);

// boot safety
// set the pump pins low BEFORE releasing the deep sleep pad hold, so the gate never floats
void forceOutputsSafe() {
  const int offPins[] = {PIN_PUMP, PIN_PERI, PIN_PROBE_PWR};
  for (int p : offPins) {
    pinMode(p, OUTPUT);
    digitalWrite(p, LOW);
    gpio_hold_dis((gpio_num_t)p);
  }
  pinMode(PIN_SENSOR_PWR, OUTPUT);
  digitalWrite(PIN_SENSOR_PWR, SENSOR_PWR_OFF);
  gpio_hold_dis((gpio_num_t)PIN_SENSOR_PWR);
  pinMode(PIN_LIGHT, OUTPUT);
  digitalWrite(PIN_LIGHT, lightOn ? HIGH : LOW);
  gpio_hold_dis((gpio_num_t)PIN_LIGHT);
  pinMode(PIN_RS485_DE, OUTPUT);
  digitalWrite(PIN_RS485_DE, LOW);
}

const char* resetReasonName(esp_reset_reason_t r) {
  switch (r) {
    case ESP_RST_POWERON:   return "power_on";
    case ESP_RST_EXT:       return "external_pin";
    case ESP_RST_SW:        return "software";
    case ESP_RST_PANIC:     return "panic";
    case ESP_RST_INT_WDT:   return "interrupt_watchdog";
    case ESP_RST_TASK_WDT:  return "task_watchdog";
    case ESP_RST_WDT:       return "watchdog";
    case ESP_RST_DEEPSLEEP: return "deep_sleep_wake";
    case ESP_RST_BROWNOUT:  return "brownout";
    default:                return "other";
  }
}

void bootSafetyCheck() {
  bootCount++;
  esp_reset_reason_t why = esp_reset_reason();
  bootReason = resetReasonName(why);
  bool pumpOff = digitalRead(PIN_PUMP) == LOW;
  bool periOff = digitalRead(PIN_PERI) == LOW;
  Serial.printf("\n[BOOT] #%u fw %s reset=%s water_pump=%s nutrient_pump=%s\n",
                bootCount, FW_VERSION, resetReasonName(why),
                pumpOff ? "OFF" : "ON!", periOff ? "OFF" : "ON!");
  if (!pumpOff || !periOff) {
    pumpsInhibited = true;
    pendingBootAlert = "boot_fault:pump_pin_high";
  } else {
    Serial.println("[BOOT] pumps OFF verified");
  }
  guardRestoreNeeded = (why != ESP_RST_DEEPSLEEP);
  // brownout/crash is usually the pump pulling the supply down
  if (why == ESP_RST_BROWNOUT || why == ESP_RST_PANIC || why == ESP_RST_INT_WDT ||
      why == ESP_RST_TASK_WDT || why == ESP_RST_WDT) {
    pendingBootAlert = String("unexpected_reset:") + resetReasonName(why);
  }
}

// I2C + INA219
bool i2cPresent(uint8_t addr) {
  Wire.beginTransmission(addr);
  return Wire.endTransmission() == 0;
}

bool inaWrite(uint8_t reg, uint16_t v) {
  Wire.beginTransmission(INA_ADDR);
  Wire.write(reg); Wire.write(uint8_t(v >> 8)); Wire.write(uint8_t(v & 0xFF));
  return Wire.endTransmission() == 0;
}

bool inaRead(uint8_t reg, uint16_t& v) {
  Wire.beginTransmission(INA_ADDR);
  Wire.write(reg);
  if (Wire.endTransmission(false) != 0) return false;
  if (Wire.requestFrom((uint16_t)INA_ADDR, (uint8_t)2) != 2) return false;
  uint16_t hi = Wire.read(), lo = Wire.read();
  v = (hi << 8) | lo;
  return true;
}

bool inaCurrentMa(float& ma) {          // + = out of the battery
  uint16_t raw;
  if (!rd.inaOk || !inaRead(0x01, raw)) return false;
  ma = int16_t(raw) * 0.01f / INA_SHUNT_OHM;   // 10 uV/bit
  return true;
}

bool inaBusV(float& v) {
  uint16_t raw;
  if (!rd.inaOk || !inaRead(0x02, raw)) return false;
  v = (raw >> 3) * 0.004f;                      // 4 mV/bit
  return true;
}

// average current over the wake, sampled every 50 ms in the wait loops.
// gaps > 1 s (light sleep) are skipped
void pmSample() {
  if (!rd.inaOk) return;
  uint32_t now = millis();
  if (pw.n && now - pw.lastMs < 50) return;
  float ma;
  if (!inaCurrentMa(ma)) return;
  uint32_t dt = pw.n ? now - pw.lastMs : 0;
  if (dt > 0 && dt <= 1000) { pw.maMs += (double)ma * dt; pw.measMs += dt; }
  pw.lastMs = now;
  pw.n++;
  if (isnan(pw.maxMa) || ma > pw.maxMa) pw.maxMa = ma;
}

void waitMs(uint32_t ms) {               // delay but keeps sampling current
  uint32_t t0 = millis();
  while (millis() - t0 < ms) { pmSample(); delay(min<uint32_t>(10, ms - (millis() - t0))); }
}

// helpers
bool timeValid() { return time(nullptr) > 1700000000; }

void lightSleepMs(uint32_t ms) {
  pw.lightMs += ms;
#if SIMULATION
  delay(ms);
#else
  esp_sleep_enable_timer_wakeup((uint64_t)ms * 1000ULL);
  esp_light_sleep_start();
#endif
}

int readAdcAvg(int pin, int n = 16) {
  long sum = 0;
  for (int i = 0; i < n; i++) { sum += analogRead(pin); delay(2); }
  return sum / n;
}

float rawToPct(int raw) {
  float pct = 100.0f * (cfg.moistRawDry - raw) / float(cfg.moistRawDry - cfg.moistRawWet);
  return constrain(pct, 0.0f, 100.0f);
}

constexpr int MIN_CAL_SPAN = 300;        // dry/wet closer than this = bad calibration

void readMoisture() {
  // let it settle, throw away the first reading
  while (millis() - sensorPwrOnMs < MOIST_SETTLE_MS) waitMs(10);
  analogRead(PIN_MOIST);
  rd.moistRaw = readAdcAvg(PIN_MOIST);
  int lo = min(cfg.moistRawDry, cfg.moistRawWet) - MOIST_MARGIN;
  int hi = max(cfg.moistRawDry, cfg.moistRawWet) + MOIST_MARGIN;
  rd.moistValid = rd.moistRaw >= lo && rd.moistRaw <= hi &&
                  abs(cfg.moistRawDry - cfg.moistRawWet) >= MIN_CAL_SPAN;
  rd.moistPct = rd.moistValid ? rawToPct(rd.moistRaw) : NAN;
}

// INA219 if there is one, else the GPIO36 divider
void readBattery() {
  float v;
  if (inaBusV(v)) { rd.battV = v; rd.battSrc = "ina219"; }
  else {
#if SIMULATION
    v = readAdcAvg(PIN_BATT) * 3.3f / 4095.0f * 2.0f;
    if (v < 0.5f) v = 3.90f;    // wokwi has nothing on 36
#else
    v = analogReadMilliVolts(PIN_BATT) * 2 / 1000.0f;
#endif
    rd.battV = v; rd.battSrc = "divider";
  }
#if ALLOW_SIM_BATT
  if (simBattV > 0) { rd.battV = simBattV; rd.battSrc = "override"; }
#endif
  rd.battValid = rd.battV >= BATT_MIN_VALID_V;
  if (!rd.battValid) { addAlert("sensor_fault:battery"); rd.battSrc = "none"; }
  float ma;
  if (inaCurrentMa(ma)) rd.battMa = ma;
}

bool reservoirOk() { return digitalRead(PIN_FLOAT) == FLOAT_WATER_OK; }

void runPump(int pin, uint32_t ms, const char* name) {
  if (pumpsInhibited) { Serial.printf("[PUMP] %s blocked (boot fault)\n", name); return; }
  if (ms > PUMP_MAX_MS) { addAlert("pump_time_limit"); ms = PUMP_MAX_MS; }
  Serial.printf("[PUMP] %s ON for %u ms\n", name, ms);
  digitalWrite(pin, HIGH);
  waitMs(ms);
  digitalWrite(pin, LOW);
  if (pin == PIN_PUMP) pumpMsThisWake += ms;
  Serial.printf("[PUMP] %s OFF\n", name);
}

// only alert if a sensor that worked before goes missing
void noteSensor(bool present, uint8_t bit, const char* name) {
  if (present) seenMask |= bit;
  else if (seenMask & bit) addAlert(String("sensor_fault:") + name);
}

// DHT11 / DHT22 (no library)
// start pulse 18 ms low (DHT11) / 1 ms (DHT22), then 80us low, 80us high, 40 bits.
// bit = 50us low + ~27us high (0) or ~70us high (1). interrupts off for the ~5 ms read (wifi is off anyway)
static portMUX_TYPE dhtMux = portMUX_INITIALIZER_UNLOCKED;

static int32_t dhtWhile(int level, uint32_t maxUs) {   // -1 = timeout
  uint32_t t0 = micros();
  while (digitalRead(PIN_DHT) == level)
    if (micros() - t0 > maxUs) return -1;
  return micros() - t0;
}

bool dhtRead(float& t, float& rh) {
  uint8_t d[5] = {0, 0, 0, 0, 0};
  pinMode(PIN_DHT, OUTPUT);
  digitalWrite(PIN_DHT, LOW);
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
  if (!ok || uint8_t(d[0] + d[1] + d[2] + d[3]) != d[4]) return false;
  if (DHT_TYPE == 11) {
    rh = d[0] + d[1] * 0.1f;
    t  = d[2] + (d[3] & 0x7F) * 0.1f;
    if (d[3] & 0x80) t = -t;
  } else {
    rh = ((d[0] << 8) | d[1]) * 0.1f;
    t  = (((d[2] & 0x7F) << 8) | d[3]) * 0.1f;
    if (d[2] & 0x80) t = -t;
  }
  return rh >= 0 && rh <= 100 && t > -40 && t < 80;
}

// Modbus RTU soil probe (optional)
uint16_t modbusCrc(const uint8_t* buf, size_t len) {
  uint16_t crc = 0xFFFF;
  for (size_t i = 0; i < len; i++) {
    crc ^= buf[i];
    for (int b = 0; b < 8; b++) crc = (crc & 1) ? (crc >> 1) ^ 0xA001 : crc >> 1;
  }
  return crc;
}

bool modbusRead(uint16_t reg, uint16_t count, uint16_t* out) {
  uint8_t req[8] = {PROBE_ADDR, 0x03, uint8_t(reg >> 8), uint8_t(reg),
                    uint8_t(count >> 8), uint8_t(count), 0, 0};
  uint16_t crc = modbusCrc(req, 6);
  req[6] = crc & 0xFF; req[7] = crc >> 8;
  while (Serial2.available()) Serial2.read();
  digitalWrite(PIN_RS485_DE, HIGH);
  Serial2.write(req, 8);
  Serial2.flush();
  digitalWrite(PIN_RS485_DE, LOW);
  const size_t need = 5 + 2 * count;
  uint8_t resp[5 + 2 * 8];
  if (need > sizeof(resp)) return false;
  size_t got = 0;
  uint32_t t0 = millis();
  while (got < need && millis() - t0 < 500) {
    if (Serial2.available()) resp[got++] = Serial2.read();
  }
  if (got < need || resp[0] != PROBE_ADDR || resp[1] != 0x03) return false;
  uint16_t rcrc = resp[need - 2] | (resp[need - 1] << 8);
  if (rcrc != modbusCrc(resp, need - 2)) return false;
  for (uint16_t i = 0; i < count; i++) out[i] = (resp[3 + 2 * i] << 8) | resp[4 + 2 * i];
  return true;
}

void readSoilProbe() {
  digitalWrite(PIN_PROBE_PWR, HIGH);
  waitMs(PROBE_WARMUP_MS);
  Serial2.begin(PROBE_BAUD, SERIAL_8N1, PIN_RS485_RX, PIN_RS485_TX);
  uint16_t r[4];
  if (modbusRead(REG_SOIL_MOIST, 4, r)) {
    lastSoilM = r[0] / 10.0f;
    lastSoilT = int16_t(r[1]) / 10.0f;
    lastEc    = r[3];
  } else {
    addAlert("sensor_fault:soil_probe");
  }
  if (PROBE_HAS_NPK) {
    uint16_t npk[3], ph;
    if (modbusRead(REG_N, 3, npk)) { lastN = npk[0]; lastP = npk[1]; lastK = npk[2]; }
    if (modbusRead(REG_SOIL_PH, 1, &ph)) lastPh = ph / 100.0f;
  }
  Serial2.end();
  digitalWrite(PIN_PROBE_PWR, LOW);
  lastProbeTs = time(nullptr);
}

// sensing
void readSensors() {
  digitalWrite(PIN_SENSOR_PWR, SENSOR_PWR_ON);
  sensorPwrOnMs = millis();
  delay(50);
  Wire.begin(PIN_SDA, PIN_SCL);

  // INA219 first so current is sampled for the whole wake
  rd.inaOk = i2cPresent(INA_ADDR) && inaWrite(0x00, INA_CFG_RUN);
  noteSensor(rd.inaOk, SEEN_INA, "ina219");
  if (rd.inaOk) delay(2);
  pmSample();

  readBattery();
  rd.reservoirOk = reservoirOk();
  readMoisture();
  if (!rd.moistValid) addAlert("sensor_fault:moisture");

  uint8_t bmeAddr = i2cPresent(0x76) ? 0x76 : (i2cPresent(0x77) ? 0x77 : 0);
  rd.bmeOk = bmeAddr && bme.begin(bmeAddr) && bme.sensorID() == 0x60;  // 0x58 would be a BMP280
  noteSensor(rd.bmeOk, SEEN_BME, "bme280");
  if (rd.bmeOk) {
    bme.setSampling(Adafruit_BME280::MODE_FORCED,
                    Adafruit_BME280::SAMPLING_X1, Adafruit_BME280::SAMPLING_X1,
                    Adafruit_BME280::SAMPLING_X1, Adafruit_BME280::FILTER_OFF);
    bme.takeForcedMeasurement();
    rd.airT = bme.readTemperature();
    rd.airRh = bme.readHumidity();
    rd.airHpa = bme.readPressure() / 100.0f;
  }

  // DHT if no BME280, retry once (they miss reads sometimes)
  if (!rd.bmeOk) {
    float t, h;
    rd.dhtOk = dhtRead(t, h);
    if (!rd.dhtOk && (seenMask & SEEN_DHT)) { waitMs(1100); rd.dhtOk = dhtRead(t, h); }
    noteSensor(rd.dhtOk, SEEN_DHT, "dht");
    if (rd.dhtOk) { rd.airT = t; rd.airRh = h; }
  }

  rd.bhOk = i2cPresent(0x23) && lightMeter.begin(BH1750::ONE_TIME_HIGH_RES_MODE);
  noteSensor(rd.bhOk, SEEN_BH, "bh1750");
  if (rd.bhOk) {
    waitMs(180);
    rd.lux = lightMeter.readLightLevel();
  }

  time_t now = time(nullptr);
  rd.probeReadNow = PROBE_PRESENT &&
                    ((!timeValid() && cycleCount % 4 == 1) ||
                     (timeValid() && now - lastProbeTs >= (time_t)PROBE_INTERVAL_S));
  if (rd.probeReadNow && rd.battValid && rd.battV >= BATT_LOW_V) readSoilProbe();

  Serial.printf("[SENS] moisture %s (raw %d)  air %s  light %s  battery %.2f V (%s)%s  reservoir %s\n",
                rd.moistValid ? String(rd.moistPct, 1).c_str() : "INVALID", rd.moistRaw,
                !isnan(rd.airT) ? (String(rd.airT, 1) + " C " + String(rd.airRh, 0) + " %RH").c_str() : "n/a",
                rd.bhOk ? (String(rd.lux, 0) + " lx").c_str() : "n/a",
                rd.battV, rd.battSrc,
                isnan(rd.battMa) ? "" : (String("  ") + String(rd.battMa, 1) + " mA").c_str(),
                rd.reservoirOk ? "OK" : "EMPTY");
}

void sensorsOff() {
  if (rd.inaOk) inaWrite(0x00, INA_CFG_OFF);
  Wire.end();
  digitalWrite(PIN_SENSOR_PWR, SENSOR_PWR_OFF);
}

// watering logic
void dailyReset() {
  if (!timeValid()) return;
  struct tm t; time_t now = time(nullptr); localtime_r(&now, &t);
  if (t.tm_yday != lastYday) {
    bool firstSync = (lastYday == -1);
    lastYday = t.tm_yday;
    if (!firstSync) { waterMlToday = 0; luxKhToday = 0; }
  }
}

// wet or bad reading resets the count
void updateDryStreak() {
  if (!rd.moistValid) {
    if (dryStreak) Serial.println("[CTRL] invalid moisture reading, dry count reset");
    dryStreak = 0;
    return;
  }
  if (rd.moistPct < cfg.moistLow) {
    if (dryStreak < 255) dryStreak++;
    Serial.printf("[CTRL] dry reading %u of %d (%.1f%% < %.1f%%)\n",
                  dryStreak, cfg.confirmReads, rd.moistPct, cfg.moistLow);
  } else {
    if (dryStreak) Serial.println("[CTRL] moisture back above threshold, dry count reset");
    dryStreak = 0;
  }
}

bool doWatering() {
  if (dryStreak == 0) return false;
  if (dryStreak < cfg.confirmReads) {
    Serial.println("[CTRL] not watering yet: waiting for confirmation");
    return false;
  }
  if (pumpsInhibited) { Serial.println("[CTRL] watering blocked: pump pin fault at boot"); return false; }
  if (faultNoRise) { Serial.println("[CTRL] watering blocked: no_rise fault not cleared"); return false; }
  if (lockoutLeftS > 0) {
    Serial.printf("[CTRL] watering paused: lockout, %u s left\n", lockoutLeftS);
    return false;
  }
  if (cfg.dailyCapMl <= 0) { Serial.println("[CTRL] watering off: daily limit is 0 mL"); return false; }
  if (!rd.reservoirOk) { addAlert("reservoir_empty"); return false; }
  if (waterMlToday >= cfg.dailyCapMl) { addAlert("daily_cap_reached"); return false; }

  Serial.println("[CTRL] dryness confirmed: watering");
  const float startPct = rd.moistPct;
  const float mlPerPulse = cfg.pumpMlPerS * cfg.pulseMs / 1000.0f;
  int pulses = 0;
  while (pulses < cfg.maxPulses) {
    if (waterMlToday + mlPerPulse > cfg.dailyCapMl) { addAlert("daily_cap_reached"); break; }
    if (!reservoirOk()) { addAlert("reservoir_empty"); break; }
    waterMlToday += mlPerPulse;          // save first so a brownout mid pulse
    saveGuard();                         // still counts it
    runPump(PIN_PUMP, cfg.pulseMs, "water");
    pulses++;
    wateredThisWakeMl += mlPerPulse;
    lightSleepMs(cfg.soakMs);
    readMoisture();
    if (!rd.moistValid) { addAlert("sensor_fault:moisture"); break; }
    Serial.printf("[CTRL] after pulse %d: moisture %.1f%%\n", pulses, rd.moistPct);
    if (rd.moistPct >= cfg.moistTarget) break;
  }

  if (pulses > 0) {
    lastWaterTs = time(nullptr);
    lockoutLeftS = cfg.lockoutS;
    Serial.printf("[CTRL] watered %d pulse(s), %.0f mL today; lockout %d s\n",
                  pulses, waterMlToday, cfg.lockoutS);
  }
  const bool rose = rd.moistValid && (rd.moistPct - startPct) >= MIN_RISE_PCT;
  if (pulses == cfg.maxPulses && !rose) {
    faultNoRise = true;
    saveGuard();
    addAlert("no_rise");
  }
  return pulses > 0 && rose;
}

void doDosing(bool wateredOk) {
#if HAS_DOSING_PUMP
  if (!wateredOk || !timeValid()) return;
  time_t now = time(nullptr);
  if (lastDoseTs == 0) { lastDoseTs = now; return; }
  if (now - lastDoseTs < (time_t)cfg.doseIntervalDays * 86400) return;
  if (lastEc >= 0 && lastEc > cfg.ecMax) return;
  if (!reservoirOk()) return;
  runPump(PIN_PERI, uint32_t(cfg.doseMl / cfg.periMlPerS * 1000.0f), "nutrient");
  dosedThisWakeMl = cfg.doseMl;
  lastDoseTs = now;
#else
  (void)wateredOk;   // fertilizer is mixed into the reservoir
#endif
}

void doGrowLight() {
  if (!isnan(rd.lux)) luxKhToday += rd.lux / 1000.0f * wakeIntervalS() / 3600.0f;
  if (!cfg.growLightPresent || !timeValid()) { lightOn = false; digitalWrite(PIN_LIGHT, LOW); return; }
  struct tm t; time_t now = time(nullptr); localtime_r(&now, &t);
  bool window = t.tm_hour >= cfg.lightStartHour && t.tm_hour < cfg.lightEndHour;
  lightOn = window && luxKhToday < cfg.luxKhTarget;
  digitalWrite(PIN_LIGHT, lightOn ? HIGH : LOW);
}

// MQTT
#if USE_TLS
WiFiClientSecure net;
#else
WiFiClient net;
#endif
PubSubClient mqtt(net);
String topicBase;

void onMessage(char* topic, byte* payload, unsigned int len) {
  String t(topic);
  if (len == 0) return;
  JsonDocument doc;
  if (deserializeJson(doc, payload, len)) return;

  if (t.endsWith("/config")) {
    gotConfig = true;
    cfg.moistLow         = doc["moist_low"]       | cfg.moistLow;
    cfg.moistTarget      = doc["moist_target"]    | cfg.moistTarget;
    cfg.confirmReads     = constrain((int)(doc["confirm_reads"] | cfg.confirmReads), 1, 10);
    cfg.moistRawDry      = doc["raw_dry"]         | cfg.moistRawDry;
    cfg.moistRawWet      = doc["raw_wet"]         | cfg.moistRawWet;
    cfg.pulseMs          = doc["pulse_ms"]        | cfg.pulseMs;
    cfg.maxPulses        = doc["max_pulses"]      | cfg.maxPulses;
    cfg.soakMs           = doc["soak_ms"]         | cfg.soakMs;
    cfg.pumpMlPerS       = doc["pump_ml_s"]       | cfg.pumpMlPerS;
    cfg.dailyCapMl       = doc["daily_cap_ml"]    | cfg.dailyCapMl;
    cfg.lockoutS         = constrain((int)(doc["lockout_s"] | cfg.lockoutS), 0, 7200);
    cfg.doseMl           = doc["dose_ml"]         | cfg.doseMl;
    cfg.periMlPerS       = doc["peri_ml_s"]       | cfg.periMlPerS;
    cfg.doseIntervalDays = doc["dose_days"]       | cfg.doseIntervalDays;
    cfg.ecMax            = doc["ec_max"]          | cfg.ecMax;
    cfg.growLightPresent = doc["grow_light"]      | cfg.growLightPresent;
    cfg.luxKhTarget      = doc["lux_kh_target"]   | cfg.luxKhTarget;
    cfg.lightStartHour   = doc["light_on_hour"]   | cfg.lightStartHour;
    cfg.lightEndHour     = doc["light_off_hour"]  | cfg.lightEndHour;
    cfg.sleepMin         = constrain((int)(doc["sleep_min"] | cfg.sleepMin), 1, 120);
    cfg.bufferOn         = doc["buffer"]          | cfg.bufferOn;
    applyLimits();
    saveSettings();
    Serial.println("[MQTT] config updated");
  } else if (t.endsWith("/cmd")) {
    if (doc["clear_fault"] | false) { faultNoRise = false; saveGuard(); Serial.println("[MQTT] fault cleared"); }
#if ALLOW_SIM_BATT
    float sb = doc["sim_batt_v"] | -1.0f;
    if (sb >= 0) { simBattV = sb; Serial.printf("[MQTT] battery override %.2f V (0 = off)\n", sb); }
#endif
    mqtt.publish((topicBase + "cmd").c_str(), (const uint8_t*)"", 0, true);
  }
}

bool connectWifi(uint32_t timeoutMs = 10000) {
  WiFi.mode(WIFI_STA);
#ifdef WIFI_STATIC_IP
  IPAddress ip, gw, sn, dns;
  ip.fromString(WIFI_STATIC_IP); gw.fromString(WIFI_GATEWAY);
  sn.fromString(WIFI_SUBNET);    dns.fromString(WIFI_DNS);
  WiFi.config(ip, gw, sn, dns);
#endif
  if (WIFI_CHANNEL > 0) WiFi.begin(WIFI_SSID, WIFI_PASS, WIFI_CHANNEL);
  else                  WiFi.begin(WIFI_SSID, WIFI_PASS);
  uint32_t t0 = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < timeoutMs) waitMs(100);
  return WiFi.status() == WL_CONNECTED;
}

void syncTimeIfNeeded() {
  configTzTime(TZ_INFO, "pool.ntp.org", "time.nrc.ca");
  if (timeValid() && cycleCount % 96 != 0) return;
  uint32_t t0 = millis();
  while (!timeValid() && millis() - t0 < 5000) waitMs(100);
}

void bufPush() {
  BufRec r;
  r.ts = (uint32_t)time(nullptr);
  r.moistRaw = (uint16_t)rd.moistRaw;
  r.battMv = rd.battValid ? (uint16_t)lroundf(rd.battV * 1000) : 0;
  r.airT10 = isnan(rd.airT) ? INT16_MIN : (int16_t)lroundf(rd.airT * 10);
  r.airRh = isnan(rd.airRh) ? 255 : (uint8_t)lroundf(rd.airRh);
  r.flags = (rd.reservoirOk ? 1 : 0) | (rd.moistValid ? 2 : 0);
  r.waterMl = (uint16_t)lroundf(min(unsentWaterMl, 65000.0f));
  r.pumpMs10 = (uint16_t)min<uint32_t>(unsentPumpMs / 10, 65000);
  r.lux = isnan(rd.lux) ? 0xFFFF : (uint16_t)min(rd.lux, 65000.0f);
  uint16_t idx = (bufHead + bufCount) % BUF_RECORDS;
  if (bufCount == BUF_RECORDS) { bufHead = (bufHead + 1) % BUF_RECORDS; bufDropped++; }
  else bufCount++;
  bufRecs[idx] = r;
  unsentWaterMl = 0; unsentPumpMs = 0;
  Serial.printf("[BUF] stored reading %u of %d\n", bufCount, BUF_RECORDS);
}

// buffered readings keep their own ts, server ignores duplicates
void bufFlush() {
  int sent = 0;
  while (bufCount && sent < BUF_FLUSH_MAX) {
    const BufRec& r = bufRecs[bufHead];
    JsonDocument b;
    b["ts"] = (long)r.ts;
    b["buffered"] = true;
    b["moist_raw"] = r.moistRaw;
    if (r.flags & 2) b["moist_pct"] = rawToPct(r.moistRaw);
    if (r.battMv) b["batt_v"] = r.battMv / 1000.0f;
    if (r.airT10 != INT16_MIN) b["air_t"] = r.airT10 / 10.0f;
    if (r.airRh != 255) b["air_rh"] = r.airRh;
    if (r.lux != 0xFFFF) b["lux"] = r.lux;
    b["reservoir_ok"] = (r.flags & 1) != 0;
    b["watered_ml"] = r.waterMl;
    b["pump_ms"] = (uint32_t)r.pumpMs10 * 10;
    String s; serializeJson(b, s);
    if (!mqtt.publish((topicBase + "telemetry").c_str(), s.c_str())) break;
    mqtt.loop();
    bufHead = (bufHead + 1) % BUF_RECORDS;
    bufCount--;
    sent++;
  }
  if (sent) Serial.printf("[BUF] sent %d buffered reading(s), %u left\n", sent, bufCount);
}

bool publishAll() {
  topicBase = String("plants/") + PLANT_ID + "/";
#if USE_TLS
  net.setInsecure();   // TODO: check the server cert (setCACert)
#endif
  mqtt.setServer(MQTT_HOST, MQTT_PORT);
  mqtt.setBufferSize(1024);
  mqtt.setCallback(onMessage);
  String clientId = String("plant-") + PLANT_ID + "-" + String((uint32_t)ESP.getEfuseMac(), HEX);
  bool ok = strlen(MQTT_USER) ? mqtt.connect(clientId.c_str(), MQTT_USER, MQTT_PASS)
                              : mqtt.connect(clientId.c_str());
  if (!ok) { Serial.println("[MQTT] connect failed"); return false; }

  bufFlush();

  JsonDocument tel;
  tel["ts"] = (long)time(nullptr);
  tel["cycle"] = cycleCount;
  tel["boot"] = bootCount;
  if (rd.battValid) tel["batt_v"] = rd.battV;
  if (!isnan(rd.battMa)) tel["batt_ma"] = rd.battMa;
  tel["moist_raw"] = rd.moistRaw;
  if (rd.moistValid) tel["moist_pct"] = rd.moistPct;
  tel["dry_streak"] = dryStreak;
  if (rd.bmeOk || rd.dhtOk) { tel["air_t"] = rd.airT; tel["air_rh"] = rd.airRh; }
  if (rd.bmeOk) tel["air_hpa"] = rd.airHpa;
  if (rd.bhOk) tel["lux"] = rd.lux;
  tel["reservoir_ok"] = rd.reservoirOk;
  tel["watered_ml"] = unsentWaterMl;     // incl. wakes where publish failed
  tel["pump_ms"] = unsentPumpMs;
  if (strcmp(bootReason, "deep_sleep_wake") != 0 && cycleCount == 1) tel["reset"] = bootReason;
  if (bufCount) tel["buf_left"] = bufCount;
  if (bufDropped) tel["buf_dropped"] = bufDropped;
  if (HAS_DOSING_PUMP) tel["dosed_ml"] = dosedThisWakeMl;
  tel["light_on"] = lightOn;
  if (prevAwakeMs) tel["prev_awake_ms"] = prevAwakeMs;
  if (prevLightSleepMs) tel["prev_light_sleep_ms"] = prevLightSleepMs;
  if (!isnan(prevAwakeMaAvg)) {
    tel["prev_awake_ma_avg"] = prevAwakeMaAvg;
    tel["prev_awake_ma_max"] = prevAwakeMaMax;
    tel["prev_awake_mah"] = prevAwakeMah;
  }
  if (rd.probeReadNow) {
    if (lastSoilM >= 0) tel["soil_moist"] = lastSoilM;
    if (!isnan(lastSoilT)) tel["soil_t"] = lastSoilT;
    if (lastEc >= 0) tel["ec_us_cm"] = lastEc;
    if (PROBE_HAS_NPK && lastN >= 0) { tel["n"] = lastN; tel["p"] = lastP; tel["k"] = lastK; }
    if (PROBE_HAS_NPK && lastPh >= 0) tel["ph"] = lastPh;
  }
  String s; serializeJson(tel, s);
  bool sentTel = mqtt.publish((topicBase + "telemetry").c_str(), s.c_str());
  if (sentTel) { unsentWaterMl = 0; unsentPumpMs = 0; }

  JsonDocument st;
  st["water_ml_today"] = waterMlToday;
  st["lux_kh_today"] = luxKhToday;
  st["last_water_ts"] = (long)lastWaterTs;
  st["fault_no_rise"] = faultNoRise;
  st["lockout_s_left"] = lockoutLeftS;
  st["pumps_inhibited"] = pumpsInhibited;
  st["batt_src"] = rd.battSrc;
  st["has_bme280"] = rd.bmeOk;
  st["has_bh1750"] = rd.bhOk;
  st["has_dht"] = rd.dhtOk;
  st["has_ina219"] = rd.inaOk;
  st["buffer_on"] = cfg.bufferOn;
  if (simBattV > 0) st["batt_override_v"] = simBattV;
  st["fw"] = FW_VERSION;
  s = ""; serializeJson(st, s);
  mqtt.publish((topicBase + "state").c_str(), s.c_str(), true);

  for (int i = 0; i < alertCount; i++) {
    JsonDocument a;
    a["kind"] = alerts[i];
    a["ts"] = (long)time(nullptr);
    String as; serializeJson(a, as);
    mqtt.publish((topicBase + "alert").c_str(), as.c_str());
  }

  // retained config comes right after subscribe, wait 250 ms more for cmd then stop
  gotConfig = false;
  mqtt.subscribe((topicBase + "config").c_str());
  mqtt.subscribe((topicBase + "cmd").c_str());
  uint32_t t0 = millis(), tCfg = 0;
  while (millis() - t0 < 1500) {
    mqtt.loop();
    waitMs(10);
    if (gotConfig && !tCfg) tCfg = millis();
    if (tCfg && millis() - tCfg > 250) break;
  }
  mqtt.disconnect();
  Serial.printf("[MQTT] published to %s (listened %u ms)\n", topicBase.c_str(), (unsigned)(millis() - t0));
  return sentTel;
}

void networkSync() {
  bool sent = false;
  if (connectWifi()) {
    syncTimeIfNeeded();
    dailyReset();
    sent = publishAll();
  } else {
    Serial.println("[NET] Wi-Fi failed; continuing on local logic");
  }
  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);
  if (!sent && cfg.bufferOn && timeValid()) bufPush();
}

// one wake, returns seconds to sleep
uint32_t runCycle() {
  cycleStartMs = millis();
  pw = PowerStats();
  cycleCount++;
  alertCount = 0;
  wateredThisWakeMl = 0;
  pumpMsThisWake = 0;
  dosedThisWakeMl = 0;
  rd = Readings();
  if (pendingBootAlert.length()) { addAlert(pendingBootAlert); pendingBootAlert = ""; }
  if (pulseClamped) { addAlert("pump_time_limit"); pulseClamped = false; }
  lockoutLeftS = lockoutLeftS > lastSleepS ? lockoutLeftS - lastSleepS : 0;
  lastSleepS = 0;
  Serial.printf("[CYCLE] %u\n", cycleCount);

  readSensors();

  // DKARDU might not cut off a flat cell, so skip wifi and sleep long
  if (rd.battValid && rd.battV < BATT_CRIT_V) {
    Serial.printf("[BATT] critical %.2f V: no Wi-Fi, sleeping %u s\n", rd.battV, CRIT_BATT_SLEEP_S);
    return CRIT_BATT_SLEEP_S;
  }
  // low or unknown battery: report but don't pump
  if (!rd.battValid || rd.battV < BATT_LOW_V) {
    if (rd.battValid) addAlert("low_battery");
    else Serial.println("[BATT] reading invalid: treated as low battery, no pumping");
    networkSync();
    return LOW_BATT_SLEEP_S;
  }

  // watering runs with wifi off, doesn't need the network
  dailyReset();
  if (!rd.reservoirOk) addAlert("reservoir_empty");
  updateDryStreak();
  bool wateredOk = doWatering();
  unsentWaterMl += wateredThisWakeMl;
  unsentPumpMs += pumpMsThisWake;
  doDosing(wateredOk);
  doGrowLight();

  networkSync();
  return wakeIntervalS();
}

void sleepFor(uint32_t seconds) {
  // goes out with the next wake's telemetry
  prevAwakeMs = millis() - cycleStartMs;
  prevAwakeMaAvg = pw.measMs ? float(pw.maMs / pw.measMs) : NAN;
  prevAwakeMaMax = pw.maxMa;
  prevAwakeMah = pw.measMs ? float(pw.maMs / 3.6e6) : NAN;
  prevLightSleepMs = pw.lightMs;
  if (pw.measMs) Serial.printf("[POWER] awake %u ms (measured %u ms, light sleep %u ms): avg %.1f mA, max %.1f mA, %.3f mAh\n",
                               prevAwakeMs, pw.measMs, pw.lightMs, prevAwakeMaAvg, prevAwakeMaMax, prevAwakeMah);
  sensorsOff();
  lastSleepS = seconds;
  digitalWrite(PIN_PUMP, LOW);
  digitalWrite(PIN_PERI, LOW);
  digitalWrite(PIN_PROBE_PWR, LOW);
  digitalWrite(PIN_SENSOR_PWR, SENSOR_PWR_OFF);
  digitalWrite(PIN_LIGHT, lightOn ? HIGH : LOW);
#if USE_DEEP_SLEEP
  const int pins[] = {PIN_PUMP, PIN_PERI, PIN_LIGHT, PIN_SENSOR_PWR, PIN_PROBE_PWR};
  for (int p : pins) gpio_hold_en((gpio_num_t)p);
  gpio_deep_sleep_hold_en();
  Serial.printf("[SLEEP] deep sleep %u s\n", seconds);
  Serial.flush();
  esp_sleep_enable_timer_wakeup((uint64_t)seconds * 1000000ULL);
  esp_deep_sleep_start();
#else
  Serial.printf("[SLEEP] simulated sleep %u s\n", seconds);
  delay(seconds * 1000UL);
#endif
}

// main
void setup() {
  forceOutputsSafe();          // pumps off first
  Serial.begin(115200);
  bootSafetyCheck();

  pinMode(PIN_FLOAT, INPUT_PULLUP);
  analogReadResolution(12);
  analogSetPinAttenuation(PIN_MOIST, ADC_11db);
  analogSetPinAttenuation(PIN_BATT, ADC_11db);
  setenv("TZ", TZ_INFO, 1); tzset();
  loadSettings();
  if (guardRestoreNeeded) restoreGuard();
}

void loop() {
  // with deep sleep this doesn't return, next wake starts in setup()
  sleepFor(runCycle());
}
