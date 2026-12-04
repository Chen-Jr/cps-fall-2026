// PC test harness for PlantCare.ino (v0.4.5). Runs the real setup()/loop() against stand-ins for the hardware.
// Written again from the old test list (the first version of this file was not kept).
//   ./harness_bench [logdir]   the 25 tests, simulator settings
//   ./harness_ship  [logdir]   shipping settings checks
// Needs the firmware built with -DSIM_DEEP_SLEEP=1 in bench mode so loop() ends in esp_deep_sleep_start (thrown as an exception here).
#include "Arduino.h"
#include "esp_stubs.h"
#include "Wire.h"
#include "Preferences.h"
#include "WiFi.h"
#include "PubSubClient.h"
#include <ArduinoJson.h>
#include <vector>
#include <string>
#include <functional>
#include <map>
#include <set>
#include <cstdarg>
#include <cstdlib>

void setup(); void loop();
extern bool pumpsInhibited;                 // firmware global, a real reboot would reset it
extern char cfg_raw[] asm("cfg");           // firmware settings struct (raw bytes), restored to its start values at every boot
#ifndef CFG_SIZE
#error "CFG_SIZE must be given by build.sh"
#endif

// ---------------------------------------------------------------- clock
static const long EPOCH0 = 1795114800L;      // Thu Nov 19 2026 14:00 America/Toronto
static uint64_t g_us = 0;
struct DeepSleep { uint64_t us; };
struct Crash {};

// ---------------------------------------------------------------- environment the tests control
struct Pub { int wake; uint64_t t; std::string topic, payload; bool retain, ok; };
struct WR  { uint64_t t; int pin; int v; };
struct Msg { int wake; std::string suffix, payload; uint32_t delayMs; bool done; };
struct Env {
  // soil / ADC
  std::function<int(int,int)> rawFn;          // (wake, read group in this wake) -> raw; used when usePot is false
  bool usePot = false;
  struct { double pct = 30, gain = 1.5, et = 0, mlPerS = 2.0, delivered = 0; } pot;   // gain = % per mL, et = % per second
  bool poisonFirst = false;                   // first ADC sample of every reading is garbage (4095)
  int battAdcRaw = 2389;                      // GPIO36 divider, 2389 = 3.85 V
  int battPinMv = 1925;                       // GPIO36 pin voltage for the shipping build (3.85 V)
  // switches
  bool floatEmpty = false;
  bool pumpStuckHigh = false;                 // digitalRead(26) is HIGH whatever the firmware writes
  bool crashOnPumpOn = false;
  // I2C
  bool inaPresent = false; double inaBusV = 3.90; double inaBaseMa = 60, inaPumpMa = 350;
  bool bmePresent = false; uint8_t bmeAddr = 0x76; int bmeId = 0x60; double bmeT = 22.5, bmeH = 45, bmeP = 101300;
  bool bhPresent = false; double bhLux = 1200;
  int inaCfg = -1; std::vector<std::pair<uint64_t,int>> inaCfgWrites;
  // DHT
  enum DhtMode { DHT_ABSENT, DHT_VALID, DHT_BADSUM } dht = DHT_ABSENT;
  uint8_t dhtBytes[5] = {55, 0, 24, 0, 0};    // RH int, RH dec, T int, T dec; [4] filled in
  int dhtStarts = 0, dhtResponses = 0; uint64_t dhtLastLowUs = 0;
  // network
  std::function<bool(int)> wifiUp;            // (wake) -> up?
  std::function<bool(int)> connectFail;
  std::function<bool(const std::string&,int)> publishFail;
  int wifiBeginCalls = 0, connectCalls = 0;
  std::vector<Msg> inbox;
  // state
  int wake = 0; esp_reset_reason_t reason = ESP_RST_POWERON, nextReason = ESP_RST_POWERON;
  int pins[40] = {0}; int mode[40] = {0};
  uint64_t pwrOnUs = 0, firstAdcUs = 0; bool adcSincePwr = false;
  int adcCalls = 0;
  std::string log; std::vector<Pub> pubs; std::vector<WR> writes;
  void inject(int w, const std::string& suffix, const std::string& payload, uint32_t delayMs) { inbox.push_back({w, suffix, payload, delayMs, false}); }
};
static Env E;
static std::vector<char> rtcInit, cfgInit;
extern char __start_rtcmem[], __stop_rtcmem[];

// ---------------------------------------------------------------- Arduino API stand-ins
SerialStub Serial, Serial2; EspClass ESP; TwoWire Wire; WiFiClass WiFi;
static bool lineStart = true;
void sim_log(const char* s) {
  for (const char* p = s; *p; p++) {
    if (lineStart) { char b[24]; snprintf(b, sizeof b, "[%9.3f s] ", g_us / 1e6); E.log += b; lineStart = false; }
    E.log += *p; if (*p == '\n') lineStart = true;
  }
}
static void stepModel(double dt) {
  if (E.usePot) {
    if (E.pins[26] == HIGH) { double ml = E.pot.mlPerS * dt; E.pot.pct += ml * E.pot.gain; E.pot.delivered += ml; }
    E.pot.pct -= E.pot.et * dt; E.pot.pct = std::max(0.0, std::min(100.0, E.pot.pct));
  }
}
static void adv(uint64_t us) { while (us) { uint64_t d = std::min<uint64_t>(us, 1000000ULL); stepModel(d / 1e6); g_us += d; us -= d; } }
void delay(uint32_t ms) { adv((uint64_t)ms * 1000ULL); }
uint32_t millis() { return (uint32_t)(g_us / 1000ULL); }
uint32_t micros() { return (uint32_t)(++g_us); }       // every poll costs 1 us
extern "C" time_t __wrap_time(time_t* t) { time_t v = EPOCH0 + (time_t)(g_us / 1000000ULL); if (t) *t = v; return v; }

// DHT line model, driven from micros()
static bool dhtFrame = false; static uint64_t dhtT0 = 0; static std::vector<std::pair<uint32_t,int>> dhtEdges;
static void dhtBuild() {
  uint8_t d[5]; memcpy(d, E.dhtBytes, 5); d[4] = (uint8_t)(d[0] + d[1] + d[2] + d[3]);
  if (E.dht == Env::DHT_BADSUM) d[4] ^= 0x5A;
  dhtEdges.clear(); uint32_t t = 0;
  dhtEdges.push_back({t, HIGH}); t += 30; dhtEdges.push_back({t, LOW}); t += 80; dhtEdges.push_back({t, HIGH}); t += 80;
  for (int i = 0; i < 40; i++) {
    bool bit = (d[i / 8] >> (7 - i % 8)) & 1;
    dhtEdges.push_back({t, LOW}); t += 50; dhtEdges.push_back({t, HIGH}); t += bit ? (68 + i % 8) : (26 + i % 3);
  }
  dhtEdges.push_back({t, LOW}); t += 50; dhtEdges.push_back({t, HIGH});
}
static int dhtLevel() {
  if (!dhtFrame) return HIGH;
  uint64_t rel = g_us - dhtT0; int lv = HIGH;
  for (auto& e : dhtEdges) { if (e.first <= rel) lv = e.second; else break; }
  return lv;
}
void pinMode(int p, int m) {
  int prev = E.mode[p]; E.mode[p] = m;
  if (p == 14 && prev == OUTPUT && m != OUTPUT && E.pins[14] == LOW) {
    E.dhtStarts++;
    uint64_t low = g_us - E.dhtLastLowUs;
    uint64_t need = (DHT_TYPE == 11) ? 18000 : 800;
    dhtFrame = false;
    if (E.dht != Env::DHT_ABSENT && low >= need) { dhtFrame = true; dhtT0 = g_us; dhtBuild(); E.dhtResponses++; }
  }
}
void digitalWrite(int p, int v) {
  if (p == 14 && v == LOW) E.dhtLastLowUs = g_us;
  if (p == 14 && v == LOW) dhtFrame = false;
  E.pins[p] = v;
  if (p == 25 || p == 26 || p == 32) {
    E.writes.push_back({g_us, p, v});
    if (p == 25 && v == HIGH) { E.pwrOnUs = g_us; E.adcSincePwr = false; }
    if (p == 26 && v == HIGH && E.crashOnPumpOn) throw Crash{};
  }
}
int digitalRead(int p) {
  if (p == 27) return E.floatEmpty ? HIGH : LOW;          // LOW = water OK
  if (p == 14) return E.mode[14] == OUTPUT ? E.pins[14] : dhtLevel();
  if (p == 26 && E.pumpStuckHigh) return HIGH;
  return E.pins[p];
}
static int rawFromModel() { return (int)lround(3000 - 18 * E.pot.pct); }
int analogRead(int p) {
  if (p == 36) return E.battAdcRaw;
  if (p != 34) return 0;
  if (!E.adcSincePwr) { E.adcSincePwr = true; E.firstAdcUs = g_us; }
  int idx = E.adcCalls++; int group = idx / 17;
  if (E.poisonFirst && idx % 17 == 0) return 4095;
  static uint32_t lcg = 12345; lcg = lcg * 1664525u + 1013904223u; int noise = (int)((lcg >> 16) % 7) - 3;
  int base = E.usePot ? rawFromModel() : (E.rawFn ? E.rawFn(E.wake, group) : 2000);
  return std::max(0, std::min(4095, base + noise));
}
uint32_t analogReadMilliVolts(int p) { return p == 36 ? E.battPinMv : 0; }

// I2C
static uint8_t inaReg = 0;
uint8_t TwoWire::endTransmission(bool) {
  if (addr == 0x40) {
    if (!E.inaPresent) return 2;
    if (nw >= 1) inaReg = buf[0];
    if (nw == 3 && buf[0] == 0) { E.inaCfg = (buf[1] << 8) | buf[2]; E.inaCfgWrites.push_back({g_us, E.inaCfg}); }
    return 0;
  }
  if (addr == 0x76 || addr == 0x77) return (E.bmePresent && addr == E.bmeAddr) ? 0 : 2;
  if (addr == 0x23) return E.bhPresent ? 0 : 2;
  return 2;
}
uint8_t TwoWire::requestFrom(uint16_t a, uint8_t n) {
  if (a != 0x40 || !E.inaPresent) return 0;
  rd = 0; rn = 2; uint16_t v = 0;
  if (inaReg == 0x01) { double ma = E.inaBaseMa + (E.pins[26] == HIGH ? E.inaPumpMa : 0); int s = (int)lround(ma * 10.0); s = std::max(-32768, std::min(32767, s)); v = (uint16_t)(int16_t)s; }
  else if (inaReg == 0x02) v = (uint16_t)(((uint16_t)(E.inaBusV / 0.004)) << 3);
  else v = 0x399F;
  out[0] = v >> 8; out[1] = v & 0xFF; return n;
}
bool h_bme_begin(uint8_t a) { return E.bmePresent && a == E.bmeAddr; }
int h_bme_id() { return E.bmeId; }
float h_bme_t() { return (float)E.bmeT; } float h_bme_h() { return (float)E.bmeH; } float h_bme_p() { return (float)E.bmeP; }
bool h_bh_begin() { return E.bhPresent; } float h_bh_lux() { return (float)E.bhLux; }

// Wi-Fi + MQTT
static uint64_t wifiBeginUs = 0; static bool wifiOn = false;
void WiFiClass::begin(const char*, const char*, int) { wifiOn = true; wifiBeginUs = g_us; E.wifiBeginCalls++; }
int WiFiClass::status() { bool up = E.wifiUp ? E.wifiUp(E.wake) : true; return (wifiOn && up && g_us - wifiBeginUs >= 1200000ULL) ? WL_CONNECTED : 0; }
static std::set<std::string> subs; static std::map<std::string,uint64_t> subUs;
static PubSubClient* g_mqtt = nullptr;
bool PubSubClient::connect(const char*) {
  g_mqtt = this; E.connectCalls++; adv(250000);
  return !(E.connectFail && E.connectFail(E.wake));
}
static bool recordPub(const char* t, const std::string& p, bool r) {
  bool ok = !(E.publishFail && E.publishFail(t, E.wake));
  E.pubs.push_back({E.wake, g_us, t, p, r, ok}); adv(5000); return ok;
}
bool PubSubClient::publish(const char* t, const char* p, bool r) { return recordPub(t, p ? p : "", r); }
bool PubSubClient::publish(const char* t, const uint8_t* p, unsigned n, bool r) { return recordPub(t, std::string((const char*)p, n), r); }
bool PubSubClient::subscribe(const char* t) { subs.insert(t); subUs[t] = g_us; return true; }
bool PubSubClient::loop() {
  for (auto& m : E.inbox) {
    if (m.done || m.wake != E.wake) continue;
    for (auto& s : subs) {
      if (s.size() >= m.suffix.size() && s.compare(s.size() - m.suffix.size(), m.suffix.size(), m.suffix) == 0 &&
          g_us >= subUs[s] + (uint64_t)m.delayMs * 1000ULL) {
        m.done = true; std::string topic = s, payload = m.payload;
        if (cb) cb((char*)topic.c_str(), (uint8_t*)payload.data(), (unsigned)payload.size());
        break;
      }
    }
  }
  return true;
}
// ESP
static uint64_t lightUs = 0;
esp_reset_reason_t esp_reset_reason() { return E.reason; }
void esp_sleep_enable_timer_wakeup(uint64_t us) { lightUs = us; }
void esp_light_sleep_start() { adv(lightUs); }
void esp_deep_sleep_start() { throw DeepSleep{lightUs}; }

// ---------------------------------------------------------------- driver
struct WakeRec { int idx = 0; uint64_t s = 0, awakeEnd = 0; uint32_t sleepS = 0; bool crashed = false; size_t logOff = 0, logEnd = 0, pubOff = 0, pubEnd = 0, wrOff = 0, wrEnd = 0; };
static std::vector<WakeRec> W;
static FILE* logFile = nullptr;

static void rtcReset() { std::copy(rtcInit.begin(), rtcInit.end(), __start_rtcmem); }
static void resetEnv() {
  E = Env(); W.clear(); g_us = 0; subs.clear(); subUs.clear(); wifiOn = false; dhtFrame = false;
  Preferences::store().clear(); rtcReset(); pumpsInhibited = false; lineStart = true;
  E.nextReason = ESP_RST_DEEPSLEEP;   // default: a unit that has been running (a power-on boot starts a lockout, tests that need it say so)
}
static void powerEvent(esp_reset_reason_t r) { rtcReset(); E.nextReason = r; adv(5000000ULL); }   // RTC lost, flash kept
static WakeRec wake(int forceReason = -1) {
  WakeRec r; r.idx = ++E.wake; r.s = g_us; r.logOff = E.log.size(); r.pubOff = E.pubs.size(); r.wrOff = E.writes.size();
  E.adcCalls = 0; E.adcSincePwr = false; subs.clear(); subUs.clear(); wifiOn = false;
  E.reason = forceReason >= 0 ? (esp_reset_reason_t)forceReason : E.nextReason;
  memcpy(cfg_raw, cfgInit.data(), CFG_SIZE);       // a real boot starts from the compiled-in settings
  pumpsInhibited = false;
  try { setup(); loop(); r.awakeEnd = g_us; }
  catch (DeepSleep& d) { r.awakeEnd = g_us; r.sleepS = (uint32_t)(d.us / 1000000ULL); adv(d.us); E.nextReason = ESP_RST_DEEPSLEEP; }
  catch (Crash&) { r.awakeEnd = g_us; r.crashed = true; rtcReset(); E.nextReason = ESP_RST_BROWNOUT; adv(1000000ULL); }
  r.logEnd = E.log.size(); r.pubEnd = E.pubs.size(); r.wrEnd = E.writes.size();
  W.push_back(r); return r;
}
static void wakes(int n) { for (int i = 0; i < n; i++) wake(); }

// ---------------------------------------------------------------- readers
static std::string wlog(int w) { auto& r = W[w - 1]; return E.log.substr(r.logOff, r.logEnd - r.logOff); }
static bool has(const std::string& hay, const char* n) { return hay.find(n) != std::string::npos; }
static int countOf(const std::string& hay, const char* n) { int c = 0; size_t p = 0; while ((p = hay.find(n, p)) != std::string::npos) { c++; p += strlen(n); } return c; }
static std::vector<const Pub*> pubsOf(int w, const char* suffix) {
  std::vector<const Pub*> v; auto& r = W[w - 1]; size_t sl = strlen(suffix);
  for (size_t i = r.pubOff; i < r.pubEnd; i++) { const Pub& p = E.pubs[i]; if (p.topic.size() >= sl && p.topic.compare(p.topic.size() - sl, sl, suffix) == 0) v.push_back(&p); }
  return v;
}
static JsonDocument jparse(const std::string& s) { JsonDocument d; deserializeJson(d, s.c_str()); return d; }
static const Pub* liveTel(int w) { for (auto p : pubsOf(w, "telemetry")) if (!has(p->payload, "\"buffered\"")) return p; return nullptr; }
static const Pub* stateOf(int w) { auto v = pubsOf(w, "state"); return v.empty() ? nullptr : v[0]; }
static double jnum(const Pub* p, const char* k, double def = NAN) { if (!p) return def; auto d = jparse(p->payload); return d[k].isNull() ? def : d[k].as<double>(); }
static bool jhas(const Pub* p, const char* k) { if (!p) return false; auto d = jparse(p->payload); return !d[k].isNull(); }
static bool jbool(const Pub* p, const char* k) { if (!p) return false; auto d = jparse(p->payload); return d[k].as<bool>(); }
static std::string jstr(const Pub* p, const char* k) { if (!p) return ""; auto d = jparse(p->payload); return d[k].isNull() ? "" : std::string(d[k].as<const char*>()); }
static std::vector<std::string> alertsOf(int w) { std::vector<std::string> v; for (auto p : pubsOf(w, "alert")) v.push_back(jstr(p, "kind")); return v; }
static bool hasAlert(int w, const char* k) { for (auto& a : alertsOf(w)) if (a == k) return true; return false; }
static int totalAlerts(int from, int to) { int n = 0; for (int w = from; w <= to; w++) n += (int)alertsOf(w).size(); return n; }
struct Pulse { uint64_t on, off; bool closed; };
static std::vector<Pulse> pulses(int w = 0) {          // pin 26, w = 0 for the whole test
  std::vector<Pulse> v; size_t a = 0, b = E.writes.size();
  if (w) { a = W[w - 1].wrOff; b = W[w - 1].wrEnd; }
  bool open = false; uint64_t on = 0;
  for (size_t i = a; i < b; i++) { const WR& x = E.writes[i]; if (x.pin != 26) continue;
    if (x.v == HIGH && !open) { open = true; on = x.t; } else if (x.v == LOW && open) { v.push_back({on, x.t, true}); open = false; } }
  if (open) v.push_back({on, 0, false});
  return v;
}
static int pumpOns(int w = 0) { return (int)pulses(w).size(); }
static int powerLine(int w, const char* key) {        // number after "listened " etc.
  std::string l = wlog(w); size_t p = l.find(key); return p == std::string::npos ? -1 : atoi(l.c_str() + p + strlen(key));
}
static int RAW(double pct) { return (int)lround(3000 - 18 * pct); }
static double secOf(uint64_t us) { return EPOCH0 + us / 1e6; }

// ---------------------------------------------------------------- test bookkeeping
struct TR { int n; std::string title; std::vector<std::string> info, fails; };
static TR* cur; static std::vector<TR> results;
static std::string fmt(const char* f, va_list a) { char b[1024]; vsnprintf(b, sizeof b, f, a); return b; }
static void inf(const char* f, ...) { va_list a; va_start(a, f); cur->info.push_back(fmt(f, a)); va_end(a); }
static void ck(bool c, const char* f, ...) { va_list a; va_start(a, f); std::string s = fmt(f, a); va_end(a); if (!c) cur->fails.push_back(s); }
static void saveLog(int n) {
  if (!logFile) return; fprintf(logFile, "===== test %d =====\n%s\n--- published ---\n", n, E.log.c_str());
  for (auto& p : E.pubs) fprintf(logFile, "[%9.3f s] wake %d %s%s %s%s\n", p.t / 1e6, p.wake, p.topic.c_str(), p.retain ? " (retained)" : "", p.payload.c_str(), p.ok ? "" : "  <failed>");
  fflush(logFile);
}
static std::string logDir;
static void runTest(int n, const char* title, void (*fn)()) {
  results.push_back({n, title, {}, {}}); cur = &results.back(); resetEnv();
  if (!logDir.empty() && !logFile) { std::string f = logDir + "/serial-and-mqtt-log.txt"; logFile = fopen(f.c_str(), "w"); }
  try { fn(); } catch (std::exception& e) { ck(false, "harness exception: %s", e.what()); } catch (...) { ck(false, "uncaught exception"); }
  saveLog(n);
}
static int printResults(const char* header, const char* allOk) {
  printf("%s\n\n", header); int bad = 0; std::vector<int> badN;
  for (auto& t : results) {
    printf("Test %d: %s\n", t.n, t.title.c_str());
    bool ok = t.fails.empty(); if (!ok) { bad++; badN.push_back(t.n); }
    for (size_t i = 0; i < t.info.size(); i++) printf("  %s%s\n", i == 0 ? (ok ? "PASS: " : "FAIL: ") : (ok ? "      " : "      "), t.info[i].c_str());
    if (t.info.empty()) printf("  %s\n", ok ? "PASS" : "FAIL");
    for (auto& f : t.fails) printf("      failed check: %s\n", f.c_str());
  }
  if (!bad) printf("RESULT: %s (%d of %d)\n", allOk, (int)results.size(), (int)results.size());
  else { printf("RESULT: %d of %d tests passed, %d FAILED (test", (int)results.size() - bad, (int)results.size(), bad); for (int n : badN) printf(" %d", n); printf(")\n"); }
  return bad;
}
static void dryConst(double pct = 20) { E.rawFn = [pct](int, int) { return RAW(pct); }; }

#ifdef HARNESS_BENCH
// ================================================================= the 25 tests (simulator settings)
// 3 s pulse, 5 s soak, 2 mL/s (6 mL per pulse), cap 36 mL, lockout 60 s, wake 20 s, LOW/CRIT sleep 60/120 s, confirm 3, low 35 %, target 55 %

static void t1() {   // reset 10 times with the pump pins left HIGH by the previous run
  int ok = 0; dryConst(50);
  esp_reset_reason_t rs[] = {ESP_RST_POWERON, ESP_RST_DEEPSLEEP, ESP_RST_BROWNOUT, ESP_RST_SW, ESP_RST_PANIC};
  for (int i = 0; i < 10; i++) {
    E.pins[26] = HIGH; E.pins[32] = HIGH; E.pins[13] = HIGH;           // left by the previous run
    if (rs[i % 5] != ESP_RST_DEEPSLEEP) rtcReset();
    WakeRec r = wake(rs[i % 5]);
    // first write to pin 26 in this boot must be LOW, no HIGH write at all, log must say verified
    bool firstLow = false, anyHigh = false;
    for (size_t k = r.wrOff; k < r.wrEnd; k++) if (E.writes[k].pin == 26) { if (!firstLow && E.writes[k].v == LOW) firstLow = true; if (E.writes[k].v == HIGH) anyHigh = true; }
    bool verified = has(wlog(r.idx), "pumps OFF verified");
    if (firstLow && !anyHigh && verified && E.pins[26] == LOW && E.pins[32] == LOW) ok++;
    else ck(false, "reset %d (%s): firstLow=%d anyHigh=%d verified=%d pin26=%d pin32=%d", i + 1, has(wlog(r.idx), "reset=") ? "see log" : "", firstLow, anyHigh, verified, E.pins[26], E.pins[32]);
  }
  ck(ok == 10, "only %d of 10 resets verified", ok);
  inf("%d resets: pump pins forced LOW as the first write, never driven HIGH, \"pumps OFF verified\" logged every time", ok);
}
static void t2() {   // a pump pin stuck HIGH in hardware blocks all pumping
  E.pumpStuckHigh = true; dryConst(20); wakes(4);
  bool detected = has(wlog(1), "water_pump=ON!");
  bool alert = true; for (int w = 1; w <= 4; w++) alert = alert && hasAlert(w, "boot_fault:pump_pin_high");
  bool inhib = true; for (int w = 1; w <= 4; w++) inhib = inhib && jbool(stateOf(w), "pumps_inhibited");
  bool blockedLog = has(wlog(3), "watering blocked: pump pin fault at boot");
  int highs = pumpOns();
  ck(detected, "boot fault not detected"); ck(alert, "boot_fault:pump_pin_high not published on every wake"); ck(inhib, "pumps_inhibited not true in state");
  ck(blockedLog, "no 'watering blocked: pump pin fault at boot' line in the log when watering was due"); ck(highs == 0, "firmware drove the pump pin HIGH %d times", highs);
  bool mlZero = true, noLatch = true, noNoRise = true;
  for (int w = 1; w <= 4; w++) { mlZero = mlZero && jnum(stateOf(w), "water_ml_today") == 0; noLatch = noLatch && !jbool(stateOf(w), "fault_no_rise"); noNoRise = noNoRise && !hasAlert(w, "no_rise"); }
  ck(mlZero, "water_ml_today did not stay 0 while the pumps were inhibited (wake 4: %.0f mL)", jnum(stateOf(4), "water_ml_today"));
  ck(noLatch, "fault_no_rise got latched while the pumps were inhibited"); ck(noNoRise, "no_rise alert sent while the pumps were inhibited");
  inf("boot fault detected on all 4 wakes, alert published, watering blocked; the firmware never drove pin 26 HIGH (%d writes)", highs);
  inf("water_ml_today = %.0f mL on every wake, fault_no_rise = %s and no no_rise alert while the pumps were inhibited", jnum(stateOf(4), "water_ml_today"), jbool(stateOf(4), "fault_no_rise") ? "true" : "false");
}
static void t3() {   // one dry reading, then wet
  E.rawFn = [](int w, int) { return w == 1 ? RAW(20) : RAW(60); }; wakes(2);
  double s1 = jnum(liveTel(1), "dry_streak"), s2 = jnum(liveTel(2), "dry_streak");
  ck(s1 == 1, "dry_streak after the dry reading = %.0f (want 1)", s1); ck(s2 == 0, "dry_streak after the wet reading = %.0f (want 0)", s2);
  ck(has(wlog(1), "dry reading 1 of 3"), "log lacks 'dry reading 1 of 3'"); ck(has(wlog(2), "dry count reset"), "log lacks the count reset");
  ck(pumpOns() == 0, "pump ran %d times", pumpOns());
  inf("dry 1 of 3 (streak %.0f) -> wet -> count reset (streak %.0f), pump never ran (%d pump writes)", s1, s2, pumpOns());
}
static void t4() {   // dry, dry, wet, dry, dry
  int seq[] = {20, 20, 60, 20, 20}; E.rawFn = [&](int w, int) { return RAW(seq[w - 1]); }; wakes(5);
  double want[] = {1, 2, 0, 1, 2}; std::string got;
  for (int w = 1; w <= 5; w++) { double s = jnum(liveTel(w), "dry_streak"); char b[16]; snprintf(b, sizeof b, "%.0f ", s); got += b; ck(s == want[w - 1], "wake %d dry_streak %.0f want %.0f", w, s, want[w - 1]); }
  ck(pumpOns() == 0, "pump ran %d times", pumpOns());
  inf("streak per wake: %sstreak restarted after the wet reading; pump never ran (%d pump writes)", got.c_str(), pumpOns());
}
static void t5() {   // a broken sensor wire mid-streak resets the count
  E.rawFn = [](int w, int) { return w == 3 ? 4095 : RAW(20); }; wakes(4);
  double s2 = jnum(liveTel(2), "dry_streak"), s3 = jnum(liveTel(3), "dry_streak"), s4 = jnum(liveTel(4), "dry_streak");
  ck(s2 == 2 && s3 == 0 && s4 == 1, "streaks %.0f %.0f %.0f (want 2 0 1)", s2, s3, s4);
  ck(hasAlert(3, "sensor_fault:moisture"), "no sensor_fault:moisture alert on the bad reading"); ck(has(wlog(3), "invalid moisture reading, dry count reset"), "no reset line in the log");
  ck(pumpOns() == 0, "pump ran");
  inf("invalid reading (raw 4095) -> sensor_fault:moisture alert, streak %.0f -> %.0f -> next dry reading %.0f; no watering", s2, s3, s4);
}
static void t6() {   // three dry readings with an empty reservoir
  E.floatEmpty = true; dryConst(20); wakes(3);
  bool a = hasAlert(1, "reservoir_empty") && hasAlert(2, "reservoir_empty") && hasAlert(3, "reservoir_empty");
  double s3 = jnum(liveTel(3), "dry_streak");
  ck(a, "reservoir_empty alert missing on a wake"); ck(s3 == 3, "streak %.0f want 3", s3); ck(pumpOns() == 0, "pump ran");
  inf("reservoir_empty alert on all 3 wakes, dry streak reached %.0f, pump never ran (%d pump writes)", s3, pumpOns());
}
static void t7() {   // real drying soil -> waters only on the 3rd consecutive dry reading
  E.usePot = true; E.pot.pct = 38; E.pot.et = 0.06; wakes(40);
  int firstWater = 0, nWater = 0, early = 0, fails = 0; double endPct = 0; char b[200]; std::string detail;
  for (int w = 1; w <= 40; w++) {
    int p = pumpOns(w); double st = jnum(liveTel(w), "dry_streak");
    if (p) { nWater++; if (!firstWater) firstWater = w; if (st < 3) early++; }
    if (hasAlert(w, "no_rise") || hasAlert(w, "sensor_fault:moisture")) fails++;
  }
  // wake before the first watering must have streak exactly 2 (so 3rd dry reading is the trigger)
  double prev = firstWater > 1 ? jnum(liveTel(firstWater - 1), "dry_streak") : -1;
  int pf = firstWater ? pumpOns(firstWater) : 0; double pctAfter = firstWater ? jnum(liveTel(firstWater + 1), "moist_pct") : NAN;
  ck(nWater >= 1, "no watering in 40 cycles"); ck(early == 0, "%d waterings started with fewer than 3 dry readings", early);
  ck(firstWater && prev == 2, "streak before first watering was %.0f (want 2)", prev); ck(fails == 0, "%d fault alerts", fails);
  ck(firstWater && pctAfter >= 55, "moisture after first watering %.1f%% < target 55%%", pctAfter);
  snprintf(b, sizeof b, "first watering on cycle %d: %d pulses, next reading %.1f%%", firstWater, pf, pctAfter); inf("%s", b);
  inf("%d waterings in 40 cycles, each with 3 or more dry readings in a row, %d fault alerts, %d early", nWater, fails, early);
}
static void t8() {   // sensor pulled out of the soil -> no_rise
  dryConst(0); wakes(9);
  int p3 = pumpOns(3), later = 0; for (int w = 4; w <= 9; w++) later += pumpOns(w);
  int blocked = 0; for (int w = 4; w <= 9; w++) if (has(wlog(w), "no_rise fault not cleared")) blocked++;
  ck(p3 == 4, "pulses in the watering wake %d (want 4)", p3); ck(hasAlert(3, "no_rise"), "no_rise alert missing"); ck(jbool(stateOf(3), "fault_no_rise"), "fault_no_rise not true in state");
  ck(later == 0, "%d pulses after the fault", later); ck(blocked == 6, "blocked line on %d of 6 later wakes", blocked);
  inf("%d pulses, then no_rise fault (alert + latched in state); further cycles blocked on %d of 6 wakes, %d later pulses", p3, blocked, later);
}
static void t9() {   // hysteresis + pulse-and-soak
  E.usePot = true; E.pot.pct = 32; wakes(3);
  auto ps = pulses(3); double minGap = 1e9, maxW = 0, minW = 1e9;
  for (size_t i = 0; i < ps.size(); i++) { double wd = (ps[i].off - ps[i].on) / 1000.0; maxW = std::max(maxW, wd); minW = std::min(minW, wd); if (i) minGap = std::min(minGap, (ps[i].on - ps[i - 1].off) / 1000.0); }
  double fin = E.pot.pct; int nP = (int)ps.size();
  ck(nP >= 2, "only %d pulses", nP); ck(minGap >= 5000, "shortest soak gap %.0f ms < 5000", minGap); ck(minW >= 3000 && maxW <= 3030, "pulse width %.0f..%.0f ms", minW, maxW);
  ck(fin >= 55, "stopped at %.1f%% (< target 55%%)", fin); ck(nP < 4, "ran all %d pulses (target should stop it earlier)", nP);
  // inside the band (35..55 %) it must not start again
  E.pot.pct = 45; int before = pumpOns(); wakes(5); int after = pumpOns();
  ck(after == before, "watered %d times inside the 35-55%% band", after - before);
  inf("%d pulses of %.0f ms, soak gaps >= %.0f ms, stopped at %.1f%% (target 55%%); at 45%% (inside the band) 5 wakes gave %d pulses", nP, minW, minGap, fin, after - before);
}
static void t10() {  // lockout then daily cap
  E.usePot = true; E.pot.pct = 20; E.pot.gain = 0.2; wakes(12);
  int p3 = pumpOns(3), p4 = pumpOns(4), p5 = pumpOns(5), p6 = pumpOns(6), later = 0; for (int w = 7; w <= 12; w++) later += pumpOns(w);
  bool l4 = has(wlog(4), "lockout"), l5 = has(wlog(5), "lockout"), cap6 = hasAlert(6, "daily_cap_reached");
  double ml = jnum(stateOf(6), "water_ml_today");
  ck(p3 == 4, "first watering %d pulses (want 4)", p3); ck(p4 == 0 && p5 == 0 && l4 && l5, "lockout did not block wakes 4 and 5 (pulses %d %d)", p4, p5);
  ck(p6 == 2, "second watering %d pulses (want 2)", p6); ck(cap6, "daily_cap_reached not raised"); ck(ml == 36, "water_ml_today %.0f (want 36)", ml); ck(later == 0, "%d pulses after the cap", later);
  inf("watered %d pulses; lockout blocked the next %d wakes; then %d pulses and daily_cap_reached at %.0f mL; %d pulses in the 6 wakes after", p3, (l4 + l5), p6, ml, later);
}
static void t11() {  // low battery
  E.battAdcRaw = 2048; dryConst(20); wakes(4);   // 3.30 V on the divider
  int slept = W[0].sleepS; bool all = true; for (int w = 1; w <= 4; w++) all = all && hasAlert(w, "low_battery") && W[w - 1].sleepS == 60;
  ck(all, "low_battery alert / 60 s sleep missing on a wake"); ck(pumpOns() == 0, "pump ran"); ck(slept == 60, "slept %d s", slept);
  inf("low_battery alert on 4 of 4 wakes (3.30 V, soil dry), pump never ran, slept %d s", slept);
}
static void t12() {  // pump time limit
  E.inject(1, "config", "{\"pulse_ms\":40000,\"daily_cap_ml\":200}", 50); dryConst(20); wakes(4);
  uint64_t maxOn = 0; for (auto& p : pulses()) if (p.closed) maxOn = std::max<uint64_t>(maxOn, p.off - p.on);
  int stored = (int)Preferences::store()["plant/pulse"]; bool alert = false; for (int w = 1; w <= 4; w++) alert = alert || hasAlert(w, "pump_time_limit");
  double maxMs = maxOn / 1000.0;
  ck(pumpOns() > 0, "pump never ran"); ck(maxMs >= 30000 && maxMs <= 30030, "longest pump run %.0f ms (want 30000)", maxMs);
  ck(alert, "pump_time_limit alert NOT sent (pulse_ms 40000 was asked for and clamped to 30000 by applyLimits(); v0.4.5 should raise the alert at the next wake)");
  inf("pulse_ms 40000 requested over MQTT; stored pulse_ms %d; longest pump run %.0f ms (%d pulses); pump_time_limit alert sent: %s", stored, maxMs, pumpOns(), alert ? "yes" : "NO");
}
static void t13() {  // no optional sensors fitted
  wakes(5); int al = totalAlerts(1, 5); auto s = stateOf(5); auto t = liveTel(5);
  ck(al == 0, "%d alerts", al); ck(!jbool(s, "has_bme280") && !jbool(s, "has_bh1750") && !jbool(s, "has_ina219") && !jbool(s, "has_dht"), "a has_* flag is true");
  ck(jstr(s, "batt_src") == "divider", "batt_src %s", jstr(s, "batt_src").c_str()); ck(!jhas(t, "air_t") && !jhas(t, "lux"), "air_t or lux in telemetry");
  inf("BME280/BH1750/INA219/DHT absent: 5 wakes, %d alerts, battery read from the %s (%.2f V)", al, jstr(s, "batt_src").c_str(), jnum(t, "batt_v"));
}
static void t14() {  // a sensor that was working disappears
  E.rawFn = [](int, int) { return RAW(50); };
  // w1 none fitted, w2 both, w3 BME280 gone (BH1750 still there), w4 both gone, w5 both back
  for (int w = 1; w <= 5; w++) { E.bmePresent = (w == 2 || w == 5); E.bhPresent = (w == 2 || w == 3 || w == 5); wake(); }
  std::vector<std::string> a[6]; for (int w = 1; w <= 5; w++) a[w] = alertsOf(w);
  ck(a[1].empty(), "alert on wake 1 before anything was seen"); ck(a[2].empty(), "alert on wake 2"); ck(a[3].size() == 1 && a[3][0] == "sensor_fault:bme280", "wake 3 alerts wrong (%zu)", a[3].size());
  ck(a[4].size() == 2, "wake 4 alerts %zu (want bme280 and bh1750)", a[4].size()); ck(a[5].empty(), "alerts on wake 5 after both came back");
  bool bh4 = false, bme4 = false; for (auto& k : a[4]) { if (k == "sensor_fault:bh1750") bh4 = true; if (k == "sensor_fault:bme280") bme4 = true; }
  ck(bh4 && bme4, "wake 4 lacks one of bme280 / bh1750"); ck(jhas(liveTel(2), "air_hpa"), "BME280 values missing on wake 2");
  inf("wake 1 none fitted: no alert; wake 3 BME280 gone: sensor_fault:bme280 only; wake 4 BH1750 gone too: both; wake 5 back: none");
}
static void t15() {  // INA219 fitted
  E.inaPresent = true; E.inaBusV = 3.72; E.usePot = true; E.pot.pct = 20; E.pot.gain = 0.2; wakes(4);
  auto t3 = liveTel(3), t4 = liveTel(4); auto s4 = stateOf(4);
  double v = jnum(t3, "batt_v"), ma = jnum(t3, "batt_ma");
  double pa = jnum(t4, "prev_awake_ms"), avg = jnum(t4, "prev_awake_ma_avg"), mx = jnum(t4, "prev_awake_ma_max"), mah = jnum(t4, "prev_awake_mah"), ls = jnum(t4, "prev_light_sleep_ms");
  int measMs = powerLine(3, "measured "); double ownAwake = (W[2].awakeEnd - W[2].s) / 1000.0;
  ck(jstr(s4, "batt_src") == "ina219", "batt_src %s", jstr(s4, "batt_src").c_str()); ck(fabs(v - 3.72) <= 0.005, "batt_v %.3f", v); ck(!isnan(ma), "no batt_ma");
  ck(ls == 20000, "light sleep %.0f ms (want 20000 for 4 soaks)", ls); ck(mx >= 400 && mx <= 411, "max current %.1f mA", mx); ck(avg > 60 && avg < mx, "avg current %.1f mA", avg);
  ck(measMs > 0 && fabs(mah - avg * measMs / 3.6e6) < 0.002, "mAh %.4f vs avg*measured %.4f", mah, avg * measMs / 3.6e6);
  ck(fabs(pa - ownAwake) < 100, "prev_awake_ms %.0f vs harness awake %.0f", pa, ownAwake); ck(E.inaCfg == 0x3998, "INA config at the end is 0x%04X (want 0x3998 power-down)", E.inaCfg);
  inf("%.2f V from INA219; last wake %.0f ms (%d ms measured, %.0f ms light sleep), avg %.0f mA, max %.0f mA, %.3f mAh; INA219 config 0x%04X (power-down) at sleep", v, pa, measMs, ls, avg, mx, mah, E.inaCfg);
}
static void t16() {  // critical battery
  E.inaPresent = true; E.inaBusV = 3.15; dryConst(20); wakes(3);
  int wb = E.wifiBeginCalls, pubsN = (int)E.pubs.size(); bool s120 = W[0].sleepS == 120 && W[1].sleepS == 120 && W[2].sleepS == 120;
  ck(wb == 0, "Wi-Fi started %d times", wb); ck(pumpOns() == 0, "pump ran"); ck(s120, "sleep %u s", W[0].sleepS); ck(pubsN == 0, "%d MQTT publishes", pubsN);
  E.inaBusV = 3.30; wake(); bool lb = hasAlert(4, "low_battery"); ck(lb, "3.30 V: no low_battery alert"); ck(E.wifiBeginCalls == 1, "3.30 V: Wi-Fi calls %d", E.wifiBeginCalls); ck(W[3].sleepS == 60, "3.30 V: slept %u s", W[3].sleepS); ck(pumpOns() == 0, "pump ran at 3.30 V");
  inf("3.15 V: Wi-Fi never started (%d calls), pump never ran, slept %u s, %d publishes; 3.30 V: low_battery path (alert %s, slept %u s)", wb, W[0].sleepS, pubsN, lb ? "yes" : "no", W[3].sleepS);
}
static void t17() {  // battery reading impossible
  dryConst(20);
  E.inaPresent = true; E.inaBusV = 0.0; wakes(3);                         // INA219 returns 0 V
  bool alert = hasAlert(1, "sensor_fault:battery") && hasAlert(3, "sensor_fault:battery"); bool noCrit = E.wifiBeginCalls == 3 && W[0].sleepS != 120;
  ck(alert, "sensor_fault:battery alert missing (INA219 reads 0 V)"); ck(noCrit, "false critical cutoff: Wi-Fi calls %d, sleep %u", E.wifiBeginCalls, W[0].sleepS); ck(!jhas(liveTel(1), "batt_v"), "batt_v published for an invalid reading");
  uint32_t sInaS = W[0].sleepS; int pInaPumps = pumpOns();
  E.inaPresent = false; E.battAdcRaw = 700; wakes(3);                      // divider reads 0.56 V (wire off / floating)
  bool alert2 = hasAlert(4, "sensor_fault:battery"); ck(alert2, "divider 0.56 V: alert missing"); ck(W[3].sleepS != 120 && E.wifiBeginCalls == 6, "divider case: false cutoff");
  E.battAdcRaw = 0; wake();                                                // exactly 0 V: SIMULATION build treats <0.5 V as 'nothing connected' = 3.90 V
  double v7 = jnum(liveTel(7), "batt_v"); bool al7 = hasAlert(7, "sensor_fault:battery");
  ck(pumpOns() == 0, "pump ran with an invalid battery");
  inf("sensor_fault:battery raised (INA219 0 V and divider 0.56 V), Wi-Fi still used, no critical cutoff (sleep %u s, not 120 s)", sInaS);
  inf("DIFFERS from v0.4.2 (\"normal schedule kept\"): v0.4.4 sleeps %u s (the 'low battery' sleep, normal is 20 s) and does not pump while the battery reading is invalid (%d pumps)", sInaS, pInaPumps);
  inf("note: in this simulator build a divider reading under 0.5 V is replaced by 3.90 V (SIMULATION code path), so exactly 0 V gave batt_v %.2f and alert %s", v7, al7 ? "yes" : "no");
}
static void t18() {  // MQTT listen window
  E.inject(1, "config", "{\"moist_low\":30}", 50); dryConst(50); wakes(2);
  int n1 = powerLine(1, "listened "), n2 = powerLine(2, "listened "); double ml = Preferences::store()["plant/mLow"];
  ck(n1 >= 300 && n1 <= 330, "listen window with a config at 50 ms: %d ms (want about 50+250+10)", n1); ck(n2 >= 1500 && n2 <= 1530, "no config: %d ms (want the 1500 cap)", n2);
  ck(has(wlog(1), "config updated"), "config not applied"); ck(ml == 30, "stored moist_low %.0f (want 30)", ml);
  inf("%d ms with a retained config (arrived 50 ms after subscribe; 250 ms after it + one 10 ms poll), %d ms without one (cap); config applied and stored (moist_low %.0f)", n1, n2, ml);
}
static void t19() {  // DHT11 on GPIO14
  dryConst(50); E.dht = Env::DHT_VALID;
  uint8_t f1[5] = {55, 0, 24, 0, 0}; memcpy(E.dhtBytes, f1, 5); wake();
  uint8_t f2[5] = {55, 3, 24, 6, 0}; memcpy(E.dhtBytes, f2, 5); wake();
  double t1v = jnum(liveTel(1), "air_t"), h1 = jnum(liveTel(1), "air_rh"), t2v = jnum(liveTel(2), "air_t"), h2 = jnum(liveTel(2), "air_rh");
  ck(fabs(t1v - 24.0) < 0.11 && fabs(h1 - 55.0) < 0.11, "frame 1 decoded %.1f C %.1f %%", t1v, h1); ck(fabs(t2v - 24.6) < 0.11 && fabs(h2 - 55.3) < 0.11, "frame 2 decoded %.1f C %.1f %%", t2v, h2);
  ck(jbool(stateOf(2), "has_dht"), "has_dht false"); ck(E.dhtLastLowUs > 0, "no start pulse");
  E.dht = Env::DHT_BADSUM; int s0 = E.dhtStarts; wake(); int tries = E.dhtStarts - s0;
  ck(hasAlert(3, "sensor_fault:dht"), "bad checksum: no sensor_fault:dht"); ck(tries == 2, "bad checksum: %d read attempts (want 2: read + retry)", tries); ck(!jhas(liveTel(3), "air_t"), "air_t published from a bad frame");
  E.dht = Env::DHT_ABSENT; wake(); ck(hasAlert(4, "sensor_fault:dht"), "unplugged: no sensor_fault:dht"); ck(!jbool(stateOf(4), "has_dht"), "has_dht true while unplugged");
  // never fitted: fresh power-on, DHT absent, no alert and no retry
  powerEvent(ESP_RST_POWERON); Preferences::store().clear(); int s1 = E.dhtStarts; wakes(2); int tries2 = E.dhtStarts - s1;
  ck(totalAlerts(5, 6) == 0, "alert although a DHT was never fitted"); ck(tries2 == 2, "never fitted: %d attempts over 2 wakes (want 1 each)", tries2);
  // start pulse length check: the model only answers a start pulse of 18 ms or more
  E.dht = Env::DHT_VALID; E.bmePresent = true; int s2 = E.dhtStarts; wake(); ck(E.dhtStarts == s2, "DHT read although a BME280 is fitted");
  inf("frames 24.0 C/55.0 %% and 24.6 C/55.3 %% decoded exactly (%.1f/%.1f and %.1f/%.1f); DHT model answers only to a start pulse >= 18 ms", t1v, h1, t2v, h2);
  inf("bad checksum -> retried once (%d attempts) -> sensor_fault:dht; unplugged -> sensor_fault:dht; never fitted -> silent (1 attempt per wake); BME280 fitted -> DHT not read", tries);
}
static void t20() {  // moisture sensor settle time and discarded first sample
  E.poisonFirst = true; dryConst(40); wake();
  double dtMs = (E.firstAdcUs - E.pwrOnUs) / 1000.0; double raw = jnum(liveTel(1), "moist_raw");
  ck(dtMs >= 300, "first ADC read only %.1f ms after GPIO25 on", dtMs); ck(E.adcCalls == 17, "%d ADC calls in one reading (want 17 = 1 discarded + 16)", E.adcCalls);
  ck(fabs(raw - RAW(40)) <= 4, "published raw %.0f vs real %d: the poisoned first sample leaked in", raw, RAW(40));
  inf("first read %.0f ms after GPIO25 on; %d ADC calls (1 discarded + 16); poisoned first sample (4095) did not reach the average: raw %.0f (true %d)", dtMs, E.adcCalls, raw, RAW(40));
}
static void t21() {  // water given in a wake whose publish fails
  E.usePot = true; E.pot.pct = 20; E.pot.gain = 0.2; E.connectFail = [](int w) { return w == 3; }; wakes(5);
  bool noTel3 = liveTel(3) == nullptr; double w4 = jnum(liveTel(4), "watered_ml"), p4 = jnum(liveTel(4), "pump_ms"), w5 = jnum(liveTel(5), "watered_ml"), p5 = jnum(liveTel(5), "pump_ms");
  int pl3 = pumpOns(3);
  ck(pl3 == 4, "watering wake pulses %d", pl3); ck(noTel3, "telemetry published in the failed wake"); ck(w4 == 24 && p4 == 12000, "next good wake reports %.0f mL / %.0f ms (want 24 / 12000)", w4, p4); ck(w5 == 0 && p5 == 0, "reported twice: %.0f mL %.0f ms on the wake after", w5, p5);
  inf("%d mL and %.0f ms of pumping (wake 3, MQTT connect failed) carried to the next published wake; the wake after reports %.0f mL / %.0f ms", (int)w4, p4, w5, p5);
}
static void t22() {  // offline buffer
  // (a) off by default
  E.wifiUp = [](int w) { return w >= 4; }; E.rawFn = [](int w, int) { return 2000 + 10 * w; }; wakes(4);
  int bufLines = countOf(E.log, "[BUF]"); int buffered = 0; for (auto& p : E.pubs) if (has(p.payload, "\"buffered\"")) buffered++;
  ck(bufLines == 0 && buffered == 0, "buffer off: %d [BUF] lines, %d buffered sends", bufLines, buffered);
  // (b) on via config over MQTT, 5 readings kept, sent oldest first
  resetEnv(); E.rawFn = [](int w, int) { return 2000 + 10 * w; }; E.wifiUp = [](int w) { return w == 1 || w == 7; };
  E.inject(1, "config", "{\"buffer\":true}", 50); wakes(7);
  std::vector<double> ts, raws; size_t liveIdx = 0, firstBuf = 1e9, lastBuf = 0; auto v = pubsOf(7, "telemetry");
  for (size_t i = 0; i < v.size(); i++) { if (has(v[i]->payload, "\"buffered\"")) { ts.push_back(jnum(v[i], "ts")); raws.push_back(jnum(v[i], "moist_raw")); firstBuf = std::min(firstBuf, i); lastBuf = i; } else liveIdx = i; }
  bool asc = true; for (size_t i = 1; i < ts.size(); i++) asc = asc && ts[i] > ts[i - 1];
  bool seq = raws.size() == 5; for (size_t i = 0; seq && i < 5; i++) seq = fabs(raws[i] - (2000 + 10 * (i + 2))) <= 4;
  ck(ts.size() == 5, "(b) %zu buffered sends (want 5)", ts.size()); ck(asc, "(b) not oldest first"); ck(seq, "(b) buffered raw values do not match wakes 2-6"); ck(lastBuf < liveIdx, "(b) buffered sends not before the live reading");
  ck(!jhas(liveTel(7), "buf_left"), "(b) buf_left still reported");
  int keptLines = countOf(E.log, "stored reading");
  // (c) full: 160 records, oldest overwritten, 40 sent per wake
  resetEnv(); Preferences::store()["plant/buf"] = 1; E.rawFn = [](int w, int) { return 2000 + (w % 100); }; E.wifiUp = [](int w) { return w > 165; };
  wakes(165); wakes(5);
  int per[6] = {0}; std::vector<double> all; for (int w = 166; w <= 170; w++) { int c = 0; for (auto p : pubsOf(w, "telemetry")) if (has(p->payload, "\"buffered\"")) { c++; all.push_back(jnum(p, "ts")); } per[w - 165] = c; }
  bool asc2 = true; for (size_t i = 1; i < all.size(); i++) asc2 = asc2 && all[i] > all[i - 1];
  double firstTs = all.empty() ? 0 : all[0]; double w6s = secOf(W[5].s), w6e = secOf(W[5].awakeEnd); double dropped = jnum(liveTel(166), "buf_dropped"), left166 = jnum(liveTel(166), "buf_left");
  ck(per[1] == 40 && per[2] == 40 && per[3] == 40 && per[4] == 40 && per[5] == 0, "(c) per wake sends %d %d %d %d %d (want 40 40 40 40 0)", per[1], per[2], per[3], per[4], per[5]);
  ck(all.size() == 160, "(c) %zu sent in total", all.size()); ck(asc2, "(c) not oldest first"); ck(firstTs >= w6s && firstTs <= w6e + 1, "(c) first sent ts is not from wake 6 (oldest 5 should be overwritten)"); ck(dropped == 5, "(c) buf_dropped %.0f (want 5)", dropped); ck(left166 == 120, "(c) buf_left %.0f (want 120)", left166);
  inf("off: nothing kept (%d [BUF] lines); on: 5 kept (%d \"stored\" lines) and sent oldest first on reconnect before the live reading", bufLines, keptLines);
  inf("full: 165 offline wakes, oldest 5 overwritten (buf_dropped %.0f), %d/%d/%d/%d sent per wake, 160 in total in order", dropped, per[1], per[2], per[3], per[4]);
}
static void t23() {  // alerts published as JSON with the pot's timestamp
  E.floatEmpty = true; dryConst(20); wake();
  auto v = pubsOf(1, "alert"); ck(!v.empty(), "no alert published");
  if (!v.empty()) { std::string k = jstr(v[0], "kind"); double ts = jnum(v[0], "ts"); double now = EPOCH0 + v[0]->t / 1e6;
    ck(k == "reservoir_empty", "kind %s", k.c_str()); ck(fabs(ts - floor(now)) <= 1, "ts %.0f vs clock %.1f", ts, now); ck(!v[0]->retain, "alert was retained");
    inf("payload %s: kind=%s;ts=%.0f (the pot's clock at publish: %.0f)", v[0]->payload.c_str(), k.c_str(), ts, floor(now)); }
}
static void t24() {  // bench battery override
  E.inaPresent = true; E.inaBusV = 3.90; dryConst(20); E.inject(2, "cmd", "{\"sim_batt_v\":3.30}", 40); E.inject(4, "cmd", "{\"sim_batt_v\":0}", 40); wakes(5);
  auto s3 = stateOf(3); auto s5 = stateOf(5); bool clr = false; for (auto p : pubsOf(2, "cmd")) if (p->payload.empty() && p->retain) clr = true;
  ck(clr, "retained cmd not cleared"); ck(hasAlert(3, "low_battery"), "wake 3: no low_battery alert"); ck(pumpOns(3) == 0 && pumpOns(4) == 0, "pump ran under the override (%d, %d pulses)", pumpOns(3), pumpOns(4)); ck(pumpOns(5) > 0, "no watering once the real battery reading was back (wake 5)");
  ck(jstr(s3, "batt_src") == "override" && fabs(jnum(s3, "batt_override_v") - 3.3) < 0.01, "wake 3 state batt_src %s", jstr(s3, "batt_src").c_str());
  ck(!hasAlert(5, "low_battery") && jstr(s5, "batt_src") == "ina219" && !jhas(s5, "batt_override_v"), "wake 5 not back to the real reading (src %s)", jstr(s5, "batt_src").c_str());
  ck(jnum(liveTel(1), "dry_streak") == 1 && jnum(liveTel(2), "dry_streak") == 2, "streak before override wrong");
  // a reset also turns the override off
  E.inject(6, "cmd", "{\"sim_batt_v\":3.30}", 40); wake(); powerEvent(ESP_RST_POWERON); wake(); bool off = !jhas(stateOf(7), "batt_override_v") && !hasAlert(7, "low_battery"); ck(off, "override survived a power-on reset");
  inf("3.30 V override (sent as a command): low_battery, no pumping in the 2 override wakes although the 3rd dry reading was due, batt_src override; {\"sim_batt_v\":0} = back to the INA219 reading (3.90 V) and watering resumes on the next wake; command message cleared (retained empty); a power-on reset also clears it");
}
static void t25() {  // brown-out / crash keeps day total and latched no_rise
  // A: no_rise latched and the water total survive a brown-out
  dryConst(0); wakes(3); double w3 = jnum(stateOf(3), "water_ml_today"); bool nr3 = jbool(stateOf(3), "fault_no_rise");
  powerEvent(ESP_RST_BROWNOUT); wake(); double w4 = jnum(stateOf(4), "water_ml_today"); bool nr4 = jbool(stateOf(4), "fault_no_rise");
  ck(w3 == 24 && nr3, "before the brown-out: %.0f mL, no_rise %d", w3, nr3); ck(w4 == 24 && nr4, "after the brown-out: %.0f mL, no_rise %d", w4, nr4);
  ck(has(wlog(4), "guard restored after brownout reset: 24 mL today"), "guard restore line missing"); ck(hasAlert(4, "unexpected_reset:brownout"), "unexpected_reset:brownout alert missing");
  int pre = pumpOns(); wakes(8); int blockedLines = 0; for (int w = 5; w <= 12; w++) if (has(wlog(w), "no_rise fault not cleared")) blockedLines++;
  ck(pumpOns() == pre, "pumped %d times with the fault latched", pumpOns() - pre); ck(blockedLines >= 1, "fault never reported as the blocker");
  E.inject(13, "cmd", "{\"clear_fault\":true}", 40); wake(); bool cleared = !jbool(stateOf(13), "fault_no_rise") || has(wlog(13), "fault cleared"); wakes(6); int after = pumpOns() - pre;
  ck(cleared, "clear_fault did not clear"); ck(after > 0, "no pumping after the fault was cleared");
  // B: power-on starts clean
  resetEnv(); dryConst(50); wake(ESP_RST_POWERON); double wb = jnum(stateOf(1), "water_ml_today"); bool nb = jbool(stateOf(1), "fault_no_rise");
  ck(has(wlog(1), "guard restored after power_on reset: 0 mL today") && wb == 0 && !nb, "fresh flash power-on: %.0f mL, no_rise %d", wb, nb);
  // yesterday's total in flash (day rolled over while it was off): total clears, the latch stays
  resetEnv(); dryConst(50); time_t t0 = EPOCH0; struct tm tm; setenv("TZ", "EST5EDT,M3.2.0,M11.1.0", 1); tzset(); localtime_r(&t0, &tm);
  Preferences::store()["guard/day"] = tm.tm_yday - 1; Preferences::store()["guard/wml"] = 30; Preferences::store()["guard/nr"] = 1; wake(ESP_RST_POWERON);
  double wc = jnum(stateOf(1), "water_ml_today"); bool nc = jbool(stateOf(1), "fault_no_rise"); ck(wc == 0 && nc, "old day in flash: %.0f mL, no_rise %d (want 0 and latched)", wc, nc);
  // C: crash right after the pump is switched on, over and over: cap must hold
  resetEnv(); dryConst(20); E.crashOnPumpOn = true; int crashes = 0, guard = 0;
  while (crashes < 6 && guard++ < 80) { WakeRec r = wake(); if (r.crashed) crashes++; }
  int onsAt6 = pumpOns(); double flash = Preferences::store()["guard/wml"]; wakes(5); int ons = pumpOns(); bool cap = false; for (int w = (int)W.size() - 4; w <= (int)W.size(); w++) cap = cap || hasAlert(w, "daily_cap_reached");
  ck(crashes == 6 && onsAt6 == 6, "%d crashes, %d pulses started", crashes, onsAt6); ck(flash == 36, "flash total %.0f mL (want 36)", flash); ck(ons == 6, "%d pulses started in total (cap should hold at 6)", ons); ck(cap, "daily_cap_reached not raised after the cap");
  inf("brown-out after a no_rise watering: %.0f mL and the latched fault restored from flash, unexpected_reset:brownout alert, no pumping until clear_fault (then %d pulses); cap held over 6 brown-outs mid pulse (%d pulses, %.0f mL, 7th attempt refused); power-on with new flash starts clean", w4, after, ons, flash);
  inf("a power-on with a total saved on an earlier day clears the total (%.0f mL) and keeps the latch (%s)", wc, nc ? "kept" : "lost");
}

int main(int argc, char** argv) {
  if (argc > 1) logDir = argv[1];
  setenv("TZ", "EST5EDT,M3.2.0,M11.1.0", 1); tzset();
  rtcInit.assign(__start_rtcmem, __stop_rtcmem); cfgInit.assign(cfg_raw, cfg_raw + CFG_SIZE);
  struct { int n; const char* t; void (*f)(); } T[] = {
    {1, "reset 10 times with the pump pins left HIGH by the previous run", t1},
    {2, "a pump pin stuck HIGH in hardware blocks all pumping", t2},
    {3, "one dry reading, then wet -> no watering", t3},
    {4, "dry, dry, wet, dry, dry -> still no watering", t4},
    {5, "a broken sensor wire mid-streak resets the count", t5},
    {6, "three dry readings with an empty reservoir -> alert, no pump", t6},
    {7, "real drying soil -> waters only on the 3rd consecutive dry reading", t7},
    {8, "sensor pulled out of the soil -> no_rise fault stops watering", t8},
    {9, "hysteresis + pulse-and-soak -> pulses separated by the soak, stops at target", t9},
    {10, "post-watering lockout, then the daily cap", t10},
    {11, "low battery -> alert, no pumping, short sleep in the simulator", t11},
    {12, "pump time limit -> a 40 s pulse is cut to 30 s with an alert", t12},
    {13, "no optional sensors fitted -> runs normally, no fault alerts", t13},
    {14, "a sensor that was working disappears -> sensor_fault alert", t14},
    {15, "INA219 fitted -> battery voltage from it, wake current profile recorded", t15},
    {16, "critical battery -> no Wi-Fi, no pump, long sleep", t16},
    {17, "battery reading impossible (wire off) -> sensor_fault:battery, no false cutoff", t17},
    {18, "MQTT listen window ends 250 ms after the retained config arrives", t18},
    {19, "DHT11 on GPIO14 (no BME280) -> air temperature and humidity", t19},
    {20, "moisture sensor gets >= 300 ms after power-on, first sample discarded", t20},
    {21, "water given in a wake whose publish fails is reported on the next good wake", t21},
    {22, "offline buffer off by default; when on, readings are kept and sent oldest first", t22},
    {23, "alerts are published as JSON with the pot's timestamp", t23},
    {24, "bench battery override (ALLOW_SIM_BATT) drives the low-battery path", t24},
    {25, "a brown-out or crash keeps the day's water total and a latched no-rise fault", t25},
  };
  for (auto& t : T) runTest(t.n, t.t, t.f);
  int bad = printResults("Firmware v0.4.5 on a rebuilt PC test harness (the original harness source was not kept; these 25 tests were written again from the old test list), bench-unit build (ALLOW_SIM_BATT 1, DHT11, simulator settings) (Dec 2).", "all checks passed");
  if (logFile) fclose(logFile);
  return bad ? 1 : 0;
}
#endif

#ifdef HARNESS_SHIP
// ================================================================= shipping-settings checks
// 2 s pulse (40 mL at 20 mL/s), 60 s soak, cap 400 mL, lockout 1800 s, wake 900 s (15 min), LOW/CRIT sleep 3600/21600 s
static void s0() {   // settings really are the shipping ones
  E.usePot = true; E.pot.pct = 20; E.pot.gain = 0.05; E.pot.mlPerS = 20; E.inject(99, "x", "", 0); wakes(3);
  auto ps = pulses(3); double wdt = ps.empty() ? 0 : (ps[0].off - ps[0].on) / 1000.0; double soak = ps.size() > 1 ? (ps[1].on - ps[0].off) / 1000.0 : 0;
  ck(W[0].sleepS == 900, "wake interval %u s", W[0].sleepS); ck(wdt >= 2000 && wdt <= 2030, "pulse %.0f ms", wdt); ck(soak >= 60000 && soak <= 60100, "soak %.0f ms", soak);
  ck(jnum(stateOf(3), "lockout_s_left") == 1800, "lockout after watering %.0f s", jnum(stateOf(3), "lockout_s_left")); ck(pumpOns(3) == 4, "%d pulses in the wake", pumpOns(3));
  inf("wake sleep %u s; pulse %.0f ms; soak between pulses %.0f ms; %d pulses x 40 mL; lockout set to %.0f s after watering; ALLOW_SIM_BATT 0", W[0].sleepS, wdt, soak, pumpOns(3), jnum(stateOf(3), "lockout_s_left"));
}
static void sa() {   // (a) does the 1800 s lockout block the next wake after a watering when the wake interval is 900 s
  E.usePot = true; E.pot.pct = 20; E.pot.gain = 0.05; E.pot.mlPerS = 20; wakes(7);
  std::string rows; int blocks = 0, watered = 0; double ml = 0;
  for (int w = 1; w <= 7; w++) {
    int p = pumpOns(w); bool paused = has(wlog(w), "watering paused: lockout"); if (paused) blocks++; if (p) watered++;
    ml = jnum(stateOf(w), "water_ml_today"); char b[160]; snprintf(b, sizeof b, "wake %d: pulses %d, lockout_s_left %.0f, paused-by-lockout %s, water_ml_today %.0f, alerts %zu", w, p, jnum(stateOf(w), "lockout_s_left"), paused ? "YES" : "no", ml, alertsOf(w).size()); inf("%s", b);
  }
  ck(blocks >= 1, "lockout never blocked a wake (%d of 7)", blocks);
  inf("RESULT (a): the 1800 s lockout blocked %d of 7 wakes; %d wakes watered (runCycle subtracts the 900 s slept at each wake, so 1800 leaves 900 and the next wake is held)", blocks, watered);
}
static void sa2() {  // control: lockout does block when the wake interval is shorter (shows the check can detect blocking)
  Preferences::store()["plant/sleep"] = 10; E.usePot = true; E.pot.pct = 20; E.pot.gain = 0.05; E.pot.mlPerS = 20; wakes(6);
  int blocks = 0; for (int w = 1; w <= 6; w++) if (has(wlog(w), "watering paused: lockout")) blocks++;
  ck(W[0].sleepS == 600, "sleep %u", W[0].sleepS); ck(blocks >= 1, "control run saw no lockout block");
  inf("control with a 10 min wake interval: lockout blocked %d wakes (sleep %u s), so the check can see a block", blocks, W[0].sleepS);
}
static void sa3() {  // after a power cut / brown-out restoreGuard() sets the lockout to the full 1800 s
  dryConst(20); wakes(2); powerEvent(ESP_RST_BROWNOUT); wakes(4);
  bool restored = has(wlog(3), "lockout 1800 s"); int paused = 0, firstPump = 0;
  for (int w = 3; w <= 6; w++) { if (has(wlog(w), "watering paused: lockout")) paused++; if (!firstPump && pumpOns(w)) firstPump = w - 2; }
  double st = jnum(stateOf(3), "lockout_s_left");
  ck(restored, "guard restore line with the 1800 s lockout missing");
  inf("brown-out reset: guard restore sets lockout 1800 s (log line %s; lockout_s_left in the first state message %.0f); the dry count restarts at 0 as well", restored ? "seen" : "NOT seen", st);
  inf("first watering after the reset came on wake %d after it (3 new dry readings needed); wakes held by the lockout: %d. The restored 1800 s lockout is already down to 0 after two 900 s wakes, before 3 new dry readings exist", firstPump, paused);
}
static void sb() {   // (b) pump pin stuck HIGH at boot: does waterMlToday still rise while pumps are inhibited
  E.pumpStuckHigh = true; E.usePot = true; E.pot.pct = 20; E.pot.gain = 0.05; E.pot.mlPerS = 20; wakes(8);
  for (int w = 1; w <= 8; w++) {
    auto s = stateOf(w); auto t = liveTel(w); char b[220];
    snprintf(b, sizeof b, "wake %d: pumps_inhibited %s, water_ml_today %.0f, fault_no_rise %s, telemetry watered_ml %.0f, pump_ms %.0f, alerts [", w, jbool(s, "pumps_inhibited") ? "true" : "false", jnum(s, "water_ml_today"), jbool(s, "fault_no_rise") ? "true" : "false", jnum(t, "watered_ml"), jnum(t, "pump_ms"));
    std::string l = b; for (auto& a : alertsOf(w)) l += a + " "; l += "]"; inf("%s", l.c_str());
  }
  double ml8 = jnum(stateOf(8), "water_ml_today"); int highs = pumpOns();
  ck(highs == 0, "firmware drove the pump %d times", highs); ck(ml8 == 0, "water_ml_today rose to %.0f mL while the pump was inhibited and never driven", ml8);
  bool nrAny = false; for (int w = 1; w <= 8; w++) nrAny = nrAny || jbool(stateOf(w), "fault_no_rise") || hasAlert(w, "no_rise");
  ck(!nrAny, "fault_no_rise latched or no_rise alert sent with the pin stuck");
  inf("RESULT (b): firmware wrote HIGH to the pump pin %d times, water_ml_today stayed %.0f mL (cap 400), no_rise latched on any wake: %s", highs, ml8, nrAny ? "YES" : "no");
  // hardware fixed: next boots with the pin free
  E.pumpStuckHigh = false; int before = (int)W.size(); wakes(6); int pAfter = pumpOns();
  bool nr = jbool(stateOf((int)W.size()), "fault_no_rise"); double ml14 = jnum(stateOf((int)W.size()), "water_ml_today");
  inf("after the pin is fixed (6 more wakes): pump pulses %d, fault_no_rise %s, water_ml_today %.0f; blocked-by-no_rise log lines: %d", pAfter, nr ? "true" : "false", ml14, [&] { int c = 0; for (int w = before + 1; w <= (int)W.size(); w++) c += has(wlog(w), "no_rise fault not cleared"); return c; }());
}

int main(int argc, char** argv) {
  if (argc > 1) logDir = argv[1];
  setenv("TZ", "EST5EDT,M3.2.0,M11.1.0", 1); tzset();
  rtcInit.assign(__start_rtcmem, __stop_rtcmem); cfgInit.assign(cfg_raw, cfg_raw + CFG_SIZE);
  struct { int n; const char* t; void (*f)(); } T[] = {
    {1, "shipping settings are in effect (2 s pulse, 20 mL/s, 400 mL cap, 1800 s lockout, 15 min wake)", s0},
    {2, "(a) 1800 s lockout vs 900 s wake interval: does the lockout block the wake after a watering", sa},
    {3, "(a) control: 10 min wake interval, lockout 1800 s", sa2},
    {4, "(a) after a brown-out the lockout restarts at the full 1800 s", sa3},
    {5, "(b) pump pin stuck HIGH at boot: water_ml_today must stay 0 and no fault may latch", sb},
  };
  for (auto& t : T) runTest(t.n, t.t, t.f);
  int bad = printResults("Firmware v0.4.5 on the rebuilt PC test harness (the original harness source was not kept), shipping settings (SIMULATION 0 code path: 2 s pulse, 20 mL/s, 400 mL cap, 1800 s lockout, 15 min wake, ALLOW_SIM_BATT 0, DHT11) (Dec 2).", "all checks passed");
  if (logFile) fclose(logFile);
  return bad ? 1 : 0;
}
#endif
