/**
 * @file DataCollector_Sketch.ino
 * @brief Edge Impulse Dual-Dataset Collector for Arduino Nano 33 BLE Sense Rev2
 *
 * Collects two datasets simultaneously over USB Serial (115200 baud):
 *   - Dataset 1 (Light / Spectral):
 *       * Onboard APDS-9960 (Wire1, 0x39): Red, Green, Blue, Clear, Ambient Lux
 *       * External Adafruit AS7343 (Wire, 0x39): 14 Spectral Channels (405nm -
 * 855nm NIR), Auto-Gain Factor, Saturation Flag, and Hardware Flicker Detection
 * (0 / 100 / 120 Hz)
 *   - Dataset 2 (Solar Power / Charger / Load):
 *       * External Adafruit INA260 (Wire, 0x40): Solar Panel Voltage (V),
 * Current (mA), Power (mW)
 *       * External Adafruit BQ25185 (Pin A3 via 100k/100k divider): 5V Boost /
 * BAT Rail Voltage (V)
 *       * Onboard Renesas HS3003 (Wire1, 0x44 on BLE33 Sense Rev2): Temperature
 * (C) & Humidity (%)
 *       * 2x MG90S Servos (D9 Pan, D10 Tilt) on BQ25185 5V Boost rail:
 * Configurable load mode (HOLD / DITHER / DETACH) to load-test the solar panel
 * & 5V boost without battery/capacitor.
 *
 * NOTE ON POWER ISOLATION:
 *   - Nano 33 BLE Sense Rev2 is powered via USB from Laptop / Raspberry Pi.
 *   - BQ25185 5V Boost powers the 2x MG90S servos (no connection to Nano VIN
 * needed during logging).
 *   - Common GND connects Nano GND, BQ25185 GND, INA260 GND, AS7343 GND, and
 * Servo GND.
 */

#include "Adafruit_AS7343.h"
#include <Arduino.h>
#include <Arduino_APDS9960.h>
#include <Wire.h>

#if __has_include(<Servo.h>)
#include <Servo.h>
#define HAS_ARDUINO_SERVO 1
#elif __has_include(<mbed.h>)
#include <mbed.h>
#define HAS_MBED_PWM 1
#endif

#if __has_include(<Arduino_APDS9960.h>)
#include <Arduino_APDS9960.h>
#define HAS_APDS9960 1
#else
#define HAS_APDS9960 0
#endif

// External I2C bus is Wire (A4 = SDA, A5 = SCL).
// Internal onboard sensor bus on Nano 33 BLE Sense Rev2 is Wire1.
extern TwoWire Wire1;

// =============================================================================
// PIN & HARDWARE DEFINITIONS
// =============================================================================
constexpr uint8_t PIN_SERVO_PAN = 9;
constexpr uint8_t PIN_SERVO_TILT = 10;
constexpr uint8_t PIN_BQ_VOLT_DIVIDER = A3; // 100k / 100k divider (2.0x ratio)

constexpr uint8_t I2C_ADDR_INA260 = 0x40; // External Wire
constexpr uint8_t I2C_ADDR_AS7343 = 0x39; // External Wire
constexpr uint8_t I2C_ADDR_HS3003 =
    0x44; // Internal Wire1 (Nano 33 BLE Sense Rev2)

// =============================================================================
// SERVO LOAD MODES (for testing BQ25185 5V Boost + Solar Panel under load)
// =============================================================================
enum ServoLoadMode : uint8_t {
  SERVO_LOAD_HOLD = 0, // PWM attached continuously at 90/45 deg
  SERVO_LOAD_DITHER =
      1, // Micro-step +/- 3 deg on each sample to create active current draw
  SERVO_LOAD_DETACH = 2 // PWM detached (minimal load on 5V boost)
};

// =============================================================================
// GLOBAL DRIVER INSTANCES & STATE
// =============================================================================
Adafruit_AS7343 g_as7343;
#if defined(HAS_ARDUINO_SERVO)
Servo g_panServo;
Servo g_tiltServo;
#elif defined(HAS_MBED_PWM)
mbed::PwmOut *g_panPwm = nullptr;
mbed::PwmOut *g_tiltPwm = nullptr;
#endif

bool g_apdsOnline = false;
bool g_as7343Online = false;
bool g_ina260Online = false;
bool g_hs3003Online = false;

uint8_t g_as7343GainIdx = (uint8_t)AS7343_GAIN_2X;
ServoLoadMode g_servoMode = SERVO_LOAD_HOLD;
bool g_ditherToggle = false;

uint32_t g_sampleIntervalMs = 5000; // Default 5.0 seconds per sample
uint32_t g_lastSampleMs = 0;

// Lookup table converting AS7343 gain enum (0..12) to floating-point multiplier
static const float AS7343_GAIN_MULTIPLIERS[13] = {
    0.5f,  1.0f,   2.0f,   4.0f,   8.0f,    16.0f,  32.0f,
    64.0f, 128.0f, 256.0f, 512.0f, 1024.0f, 2048.0f};

// =============================================================================
// INA260 DIRECT I2C DRIVER (External Wire @ 0x40)
// =============================================================================
bool ina260ReadReg(uint8_t reg, uint16_t &outVal) {
  Wire.beginTransmission(I2C_ADDR_INA260);
  Wire.write(reg);
  if (Wire.endTransmission() != 0)
    return false;
  if (Wire.requestFrom(I2C_ADDR_INA260, (uint8_t)2) != 2)
    return false;
  uint8_t msb = Wire.read();
  uint8_t lsb = Wire.read();
  outVal = ((uint16_t)msb << 8) | lsb;
  return true;
}

bool ina260WriteReg(uint8_t reg, uint16_t val) {
  Wire.beginTransmission(I2C_ADDR_INA260);
  Wire.write(reg);
  Wire.write((uint8_t)(val >> 8));
  Wire.write((uint8_t)(val & 0xFF));
  return (Wire.endTransmission() == 0);
}

bool initINA260() {
  uint16_t manuf = 0, die = 0;
  if (!ina260ReadReg(0xFE, manuf) || manuf != 0x5449)
    return false;
  if (!ina260ReadReg(0xFF, die) || (die & 0xFFF0) != 0x2270)
    return false;
  // Config: 16-sample avg (0b010 << 9), 1.1ms VBUS/ISHCT (0b100 << 6 | 0b100 <<
  // 3), Continuous (0b111)
  uint16_t cfg = 0x6000 | (0b010 << 9) | (0b100 << 6) | (0b100 << 3) | 0b111;
  return ina260WriteReg(0x00, cfg);
}

bool readINA260(float &vBusV, float &currentMA, float &powerMW) {
  if (!g_ina260Online) {
    if (initINA260())
      g_ina260Online = true;
    else
      return false;
  }
  uint16_t rawI = 0, rawV = 0, rawP = 0;
  if (!ina260ReadReg(0x01, rawI) || !ina260ReadReg(0x02, rawV) ||
      !ina260ReadReg(0x03, rawP)) {
    g_ina260Online = false;
    return false;
  }
  vBusV = (float)rawV * 0.00125f;             // 1.25 mV / LSB
  currentMA = (float)((int16_t)rawI) * 1.25f; // 1.25 mA / LSB (signed)
  powerMW = (float)rawP * 10.0f;              // 10.0 mW / LSB
  return true;
}

// =============================================================================
// HS3003 DIRECT I2C DRIVER (Internal Wire1 @ 0x44 on Nano 33 BLE Sense Rev2)
// =============================================================================
bool initHS3003() {
  Wire1.begin();
  Wire1.beginTransmission(I2C_ADDR_HS3003);
  return (Wire1.endTransmission() == 0);
}

bool readHS3003(float &tempC, float &humidityPct) {
  if (!g_hs3003Online)
    return false;

  // Wake & trigger measurement request on HS3003
  Wire1.beginTransmission(I2C_ADDR_HS3003);
  if (Wire1.endTransmission() != 0)
    return false;
  delay(36); // HS3003 14-bit conversion takes ~33.9 ms

  if (Wire1.requestFrom(I2C_ADDR_HS3003, (uint8_t)4) != 4)
    return false;
  uint8_t b0 = Wire1.read();
  uint8_t b1 = Wire1.read();
  uint8_t b2 = Wire1.read();
  uint8_t b3 = Wire1.read();

  uint16_t rawHum = ((uint16_t)(b0 & 0x3F) << 8) | b1;
  uint16_t rawTemp = ((uint16_t)b2 << 6) | (b3 >> 2);

  humidityPct = ((float)rawHum / 16383.0f) * 100.0f;
  tempC = ((float)rawTemp / 16383.0f) * 165.0f - 40.0f;
  return true;
}

// =============================================================================
// AS7343 FLICKER DETECTION + 14-CHANNEL SPECTRAL READ
// =============================================================================
void setAS7343FlickerGain(uint8_t gainIdx) {
  if (gainIdx > (uint8_t)AS7343_GAIN_2048X) {
    gainIdx = (uint8_t)AS7343_GAIN_2048X;
  }
  // Register FD_TIME_2 (0xE2): bits [7:3] = FD_GAIN, bits [2:0] = FD_TIME MSB
  // (default 0x01)
  Wire.beginTransmission(I2C_ADDR_AS7343);
  Wire.write(AS7343_FD_TIME_2);
  Wire.write((uint8_t)((gainIdx << 3) | 0x01));
  Wire.endTransmission();
}

bool initAS7343() {
  if (!g_as7343.begin(I2C_ADDR_AS7343, &Wire)) {
    return false;
  }
  g_as7343.setATIME(29); // ~50 ms per cycle
  g_as7343.setASTEP(599);
  g_as7343.setSMUXMode(
      AS7343_SMUX_18CH); // All 14 distinct channels in 3 cycles
  g_as7343GainIdx = (uint8_t)AS7343_GAIN_2X;
  g_as7343.setGain((as7343_gain_t)g_as7343GainIdx);
  setAS7343FlickerGain(
      g_as7343GainIdx); // Sync FD_GAIN (starts at 2x instead of 256x)
  g_as7343.enableLED(false);
  return true;
}

/**
 * @brief Runs AS7343 hardware flicker detection pass (detects 100 Hz / 120 Hz
 * AC light modulation) Automatically steps down FD_GAIN and retries if
 * FD_SATURATION_DETECTED (bit 4) is set.
 * @param outFlickerHz  0 = None/Sunlight/DC LED, 100 = 100Hz AC, 120 = 120Hz AC
 * @param outRawStatus  Raw FD_STATUS register (0xE3) byte
 */
void measureAS7343Flicker(uint16_t &outFlickerHz, uint8_t &outRawStatus) {
  outFlickerHz = 0;
  outRawStatus = 0;
  if (!g_as7343Online)
    return;

  uint8_t fdGain = g_as7343GainIdx;

  for (uint8_t attempt = 0; attempt < 3; attempt++) {
    setAS7343FlickerGain(fdGain);

    // Clear sticky FD_STATUS bits by writing 0x3C to register 0xE3
    Wire.beginTransmission(I2C_ADDR_AS7343);
    Wire.write(AS7343_FD_STATUS);
    Wire.write(0x3C);
    Wire.endTransmission();

    // Enable Flicker Detection engine (FDEN bit 6 in ENABLE register)
    g_as7343.enableFlickerDetection(true);

    // Wait up to 200 ms for FD_MEASUREMENT_VALID (bit 5 = 0x20) or
    // FD_SATURATION (bit 4 = 0x10)
    uint32_t t0 = millis();
    uint8_t status = 0;
    while (millis() - t0 < 200) {
      status = g_as7343.getFlickerStatus();
      if (status & 0x30)
        break; // Valid (0x20) or Saturated (0x10)
      delay(2);
    }
    outRawStatus = status;

    // If FD_SATURATION_DETECTED (bit 4 = 0x10) and we can lower gain, step down
    // and retry
    if ((status & 0x10) && fdGain > 0) {
      g_as7343.enableFlickerDetection(false);
      fdGain = (fdGain >= 2) ? (fdGain - 2) : 0;
      continue;
    }
    break;
  }

  as7343_flicker_t freq = g_as7343.getFlickerFrequency();
  outFlickerHz = (uint16_t)freq;

  g_as7343.enableFlickerDetection(false);
}

// =============================================================================
// BQ25185 RAIL / BATTERY DIVIDER ADC READ (Pin A3)
// =============================================================================
float readBQRailVoltage() {
  uint32_t sum = 0;
  for (uint8_t i = 0; i < 16; i++) {
    sum += analogRead(PIN_BQ_VOLT_DIVIDER);
  }
  float avgCode = (float)sum / 16.0f;
  float pinV = (avgCode / 4095.0f) * 3.3f;
  return pinV * 2.0f; // 100k / 100k voltage divider (2:1 ratio)
}

// =============================================================================
// SERVO LOAD CONTROL (Supports Arduino Servo OR Mbed Hardware 50Hz PwmOut)
// =============================================================================
static uint16_t degToPulseUs(int deg) {
  if (deg < 0)
    deg = 0;
  if (deg > 180)
    deg = 180;
  return (uint16_t)(544 + ((uint32_t)deg * (2400 - 544)) / 180);
}

void writeServosDeg(int panDeg, int tiltDeg) {
#if defined(HAS_ARDUINO_SERVO)
  if (!g_panServo.attached())
    g_panServo.attach(PIN_SERVO_PAN, 544, 2400);
  if (!g_tiltServo.attached())
    g_tiltServo.attach(PIN_SERVO_TILT, 544, 2400);
  g_panServo.write(panDeg);
  g_tiltServo.write(tiltDeg);
#elif defined(HAS_MBED_PWM)
  if (g_panPwm == nullptr) {
    g_panPwm = new mbed::PwmOut(digitalPinToPinName(PIN_SERVO_PAN));
    g_panPwm->period_us(20000); // Standard 50 Hz servo period
  }
  if (g_tiltPwm == nullptr) {
    g_tiltPwm = new mbed::PwmOut(digitalPinToPinName(PIN_SERVO_TILT));
    g_tiltPwm->period_us(20000);
  }
  g_panPwm->pulsewidth_us(degToPulseUs(panDeg));
  g_tiltPwm->pulsewidth_us(degToPulseUs(tiltDeg));
#else
  pinMode(PIN_SERVO_PAN, OUTPUT);
  pinMode(PIN_SERVO_TILT, OUTPUT);
#endif
}

void detachServosLoad() {
#if defined(HAS_ARDUINO_SERVO)
  g_panServo.detach();
  g_tiltServo.detach();
#elif defined(HAS_MBED_PWM)
  if (g_panPwm != nullptr)
    g_panPwm->pulsewidth_us(0);
  if (g_tiltPwm != nullptr)
    g_tiltPwm->pulsewidth_us(0);
#endif
}

void applyServoLoadMode(ServoLoadMode mode) {
  g_servoMode = mode;
  if (mode == SERVO_LOAD_DETACH) {
    detachServosLoad();
  } else {
    writeServosDeg(90, 45);
  }
}

void stepServoLoadBeforeSample() {
  if (g_servoMode == SERVO_LOAD_DITHER) {
    g_ditherToggle = !g_ditherToggle;
    int panAngle = g_ditherToggle ? 93 : 87;
    int tiltAngle = g_ditherToggle ? 48 : 42;
    writeServosDeg(panAngle, tiltAngle);
    delay(40); // Sample while/right after servo draws load current from BQ25185
               // 5V boost
  }
}

// =============================================================================
// ACQUIRE ALL SENSORS & EMIT ONE JSON LINE OVER SERIAL
// =============================================================================
void captureAndSendSample() {
  // 1. Trigger servo load step if in DITHER mode so INA260 & BQ25185 see active
  // load
  stepServoLoadBeforeSample();

  // 2. Read Dataset 2: Power (INA260 + BQ25185 A3 + HS3003 Temp/Hum)
  float panelV = 0.0f, panelMA = 0.0f, panelMW = 0.0f;
  bool inaOk = readINA260(panelV, panelMA, panelMW);
  float bqRailV = readBQRailVoltage();

  float tempC = 25.0f, humPct = 50.0f;
  bool tempOk = readHS3003(tempC, humPct);

  // 3. Read Dataset 1 Part A: Onboard APDS-9960 (R, G, B, Clear, Lux)
  int apdsR = 0, apdsG = 0, apdsB = 0, apdsC = 0;
  float apdsLux = 0.0f;
#if HAS_APDS9960
  if (!g_apdsOnline) {
    g_apdsOnline = APDS.begin();
  }
  if (g_apdsOnline) {
    uint32_t waitStart = millis();
    bool colorReady = false;
    while (millis() - waitStart < 150) {
      if (APDS.colorAvailable()) {
        colorReady = true;
        break;
      }
      delay(5);
    }
    if (colorReady && APDS.readColor(apdsR, apdsG, apdsB, apdsC)) {
      apdsLux = (float)apdsC * 1.25f;
      APDS.colorAvailable(); // Re-enable ALS color engine immediately for the
                             // next sample
    }
  }
#endif

  // 4. Read Dataset 1 Part B: External AS7343 (14 channels + Auto-Gain +
  // Flicker Detection)
  uint16_t raw18[18] = {0};
  bool specOk = false;
  bool specSat = false;
  uint8_t usedGainIdx = g_as7343GainIdx;
  float usedGainFactor = AS7343_GAIN_MULTIPLIERS[usedGainIdx];
  uint16_t flickerHz = 0;
  uint8_t flickerStatus = 0;

  if (!g_as7343Online) {
    g_as7343Online = initAS7343();
  }

  if (g_as7343Online) {
    if (g_as7343.readAllChannels(raw18)) {
      specOk = true;

      // At ATIME=29, ASTEP=599, the AS7343 hardware full-scale count ceiling
      // is: (ATIME + 1) * (ASTEP + 1) = 30 * 600 = 18000 (and readAllChannels()
      // clears STATUS2 when calling stopMeasurement()). Detect saturation
      // against the 18000 ceiling too.
      uint16_t peak = 0;
      for (uint8_t i = 0; i < 18; i++) {
        if (raw18[i] > peak)
          peak = raw18[i];
      }
      specSat = g_as7343.isAnalogSaturated() || g_as7343.isDigitalSaturated() ||
                (peak >= 17999);

      // Measure hardware flicker frequency (0, 100, or 120 Hz)
      measureAS7343Flicker(flickerHz, flickerStatus);

      // Auto-range gain for next sample (step down above 14000 / 18000
      // full-scale; step up below 600)
      if ((specSat || peak >= 14000) &&
          g_as7343GainIdx > (uint8_t)AS7343_GAIN_0_5X) {
        if (peak >= 17999 && g_as7343GainIdx >= 2) {
          g_as7343GainIdx -= 2; // Fast 4x step-down when clipped at ceiling
        } else {
          g_as7343GainIdx--;
        }
        g_as7343.setGain((as7343_gain_t)g_as7343GainIdx);
      } else if (!specSat && peak < 600 &&
                 g_as7343GainIdx < (uint8_t)AS7343_GAIN_256X) {
        g_as7343GainIdx++;
        g_as7343.setGain((as7343_gain_t)g_as7343GainIdx);
      }
    } else {
      g_as7343Online = false;
    }
  }

  // Map 18-channel buffer into logical wavelength order (405nm -> 855nm +
  // Clear)
  uint16_t f1_405 = raw18[AS7343_CHANNEL_F1];
  uint16_t f2_425 = raw18[AS7343_CHANNEL_F2];
  uint16_t fz_450 = raw18[AS7343_CHANNEL_FZ];
  uint16_t f3_475 = raw18[AS7343_CHANNEL_F3];
  uint16_t f4_515 = raw18[AS7343_CHANNEL_F4];
  uint16_t f5_550 = raw18[AS7343_CHANNEL_F5];
  uint16_t fy_555 = raw18[AS7343_CHANNEL_FY];
  uint16_t fxl_600 = raw18[AS7343_CHANNEL_FXL];
  uint16_t f6_640 = raw18[AS7343_CHANNEL_F6];
  uint16_t f7_690 = raw18[AS7343_CHANNEL_F7];
  uint16_t f8_745 = raw18[AS7343_CHANNEL_F8];
  uint16_t nir_855 = raw18[AS7343_CHANNEL_NIR];
  uint16_t vis_tl = raw18[AS7343_CHANNEL_VIS_TL_0];
  uint16_t vis_br = raw18[AS7343_CHANNEL_VIS_BR_0];

  // Emit single-line JSON packet prefixed with "DATA:" for reliable parsing
  Serial.print(F("DATA:{"));
  Serial.print(F("\"ms\":"));
  Serial.print(millis());
  Serial.print(F(",\"apds_ok\":"));
  Serial.print(g_apdsOnline ? 1 : 0);
  Serial.print(F(",\"spec_ok\":"));
  Serial.print(specOk ? 1 : 0);
  Serial.print(F(",\"ina_ok\":"));
  Serial.print(inaOk ? 1 : 0);
  Serial.print(F(",\"temp_ok\":"));
  Serial.print(tempOk ? 1 : 0);

  // Dataset 1 fields (APDS-9960 + AS7343 + Flicker)
  Serial.print(F(",\"apds_r\":"));
  Serial.print(apdsR);
  Serial.print(F(",\"apds_g\":"));
  Serial.print(apdsG);
  Serial.print(F(",\"apds_b\":"));
  Serial.print(apdsB);
  Serial.print(F(",\"apds_clear\":"));
  Serial.print(apdsC);
  Serial.print(F(",\"apds_lux\":"));
  Serial.print(apdsLux, 2);

  Serial.print(F(",\"f1_405nm\":"));
  Serial.print(f1_405);
  Serial.print(F(",\"f2_425nm\":"));
  Serial.print(f2_425);
  Serial.print(F(",\"fz_450nm\":"));
  Serial.print(fz_450);
  Serial.print(F(",\"f3_475nm\":"));
  Serial.print(f3_475);
  Serial.print(F(",\"f4_515nm\":"));
  Serial.print(f4_515);
  Serial.print(F(",\"f5_550nm\":"));
  Serial.print(f5_550);
  Serial.print(F(",\"fy_555nm\":"));
  Serial.print(fy_555);
  Serial.print(F(",\"fxl_600nm\":"));
  Serial.print(fxl_600);
  Serial.print(F(",\"f6_640nm\":"));
  Serial.print(f6_640);
  Serial.print(F(",\"f7_690nm\":"));
  Serial.print(f7_690);
  Serial.print(F(",\"f8_745nm\":"));
  Serial.print(f8_745);
  Serial.print(F(",\"nir_855nm\":"));
  Serial.print(nir_855);
  Serial.print(F(",\"vis_clear_tl\":"));
  Serial.print(vis_tl);
  Serial.print(F(",\"vis_clear_br\":"));
  Serial.print(vis_br);
  Serial.print(F(",\"spec_gain_x\":"));
  Serial.print(usedGainFactor, 1);
  Serial.print(F(",\"spec_sat\":"));
  Serial.print(specSat ? 1 : 0);
  Serial.print(F(",\"flicker_hz\":"));
  Serial.print(flickerHz);
  Serial.print(F(",\"flicker_stat\":"));
  Serial.print(flickerStatus);

  // Dataset 2 fields (INA260 + BQ25185 + Temp/Hum + Servo Mode)
  Serial.print(F(",\"panel_V\":"));
  Serial.print(panelV, 4);
  Serial.print(F(",\"panel_mA\":"));
  Serial.print(panelMA, 2);
  Serial.print(F(",\"panel_mW\":"));
  Serial.print(panelMW, 2);
  Serial.print(F(",\"bq_rail_V\":"));
  Serial.print(bqRailV, 3);
  Serial.print(F(",\"temp_C\":"));
  Serial.print(tempC, 2);
  Serial.print(F(",\"hum_pct\":"));
  Serial.print(humPct, 1);
  Serial.print(F(",\"servo_mode\":"));
  Serial.print((int)g_servoMode);
  Serial.println(F("}"));
}

// =============================================================================
// SERIAL COMMAND PARSER (from Python Collector UI)
// =============================================================================
void handleSerialCommands() {
  while (Serial.available() > 0) {
    String line = Serial.readStringUntil('\n');
    line.trim();
    if (line.length() == 0)
      continue;

    if (line.startsWith("INTERVAL:")) {
      uint32_t ms = (uint32_t)line.substring(9).toInt();
      if (ms >= 500 && ms <= 3600000) {
        g_sampleIntervalMs = ms;
        g_lastSampleMs = millis();
        Serial.print(F("INFO:Interval set to "));
        Serial.print(g_sampleIntervalMs);
        Serial.println(F(" ms"));
      }
    } else if (line == "SERVO:HOLD") {
      applyServoLoadMode(SERVO_LOAD_HOLD);
      Serial.println(F("INFO:Servo load mode = HOLD (90/45 deg attached)"));
    } else if (line == "SERVO:DITHER") {
      applyServoLoadMode(SERVO_LOAD_DITHER);
      Serial.println(
          F("INFO:Servo load mode = DITHER (+/- 3 deg step per sample)"));
    } else if (line == "SERVO:DETACH") {
      applyServoLoadMode(SERVO_LOAD_DETACH);
      Serial.println(F("INFO:Servo load mode = DETACH (PWM off)"));
    } else if (line == "SAMPLE_NOW") {
      g_lastSampleMs = millis();
      captureAndSendSample();
    }
  }
}

// =============================================================================
// SETUP & LOOP
// =============================================================================
void setup() {
  Serial.begin(115200);
  uint32_t t0 = millis();
  while (!Serial && (millis() - t0 < 2500)) {
  }

  analogReadResolution(12);
  pinMode(PIN_BQ_VOLT_DIVIDER, INPUT);

  // Initialize external I2C bus (Pins A4 = SDA, A5 = SCL)
  Wire.begin();
  Wire.setClock(400000);

// 1. Initialize onboard APDS-9960 (Wire1) and keep ALS color engine armed
#if HAS_APDS9960
  g_apdsOnline = APDS.begin();
  if (g_apdsOnline) {
    APDS.colorAvailable();
  }
#endif

  // 2. Initialize onboard HS3003 Temp/Humidity (Wire1, 0x44 on Nano 33 BLE
  // Sense Rev2)
  g_hs3003Online = initHS3003();

  // 3. Initialize external AS7343 Spectral + Flicker Sensor (Wire, 0x39)
  g_as7343Online = initAS7343();

  // 4. Initialize external INA260 Power Sensor (Wire, 0x40)
  g_ina260Online = initINA260();

  // 5. Initialize 2x MG90S Servos on D9 & D10 (powered by BQ25185 5V boost)
  applyServoLoadMode(SERVO_LOAD_HOLD);

  Serial.println(F("INFO:Edge Impulse Dual Data Collector Ready"));
  g_lastSampleMs = millis();
  captureAndSendSample();
}

void loop() {
  handleSerialCommands();

  uint32_t now = millis();
  if (now - g_lastSampleMs >= g_sampleIntervalMs) {
    g_lastSampleMs = now;
    captureAndSendSample();
  }
}
