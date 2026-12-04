// runs the real PlantCare.ino on the PC against a simple pot model
// ./plantsim <scenario 1-7> <outdir>
#include "Arduino.h"
#include "esp_stubs.h"
#include "Wire.h"
#include "Preferences.h"
#include "WiFi.h"
#include "PubSubClient.h"
#include <random>
#include <vector>
#include <string>
#include <stdexcept>

void setup(); void loop();

// virtual clock + plant model
static const long EPOCH0 = 1795114800L;      // Thu Nov 19 2026 14:00 America/Toronto
static uint64_t g_ms = 0;                    // fake millis
static uint32_t g_tick = 0;
struct Model {
  double W = 300;        // soil water, mL (1000 mL = 100 %)
  double Ws = 300;       // what the sensor sees (infiltration lag)
  double R = 5000;       // reservoir, mL
  double battV = 3.95;
  bool sensorInAir = false;
  bool pump = false;
  double deliveredToday = 0; int day = -1;
  double deliveredTotal = 0;
} M;
static std::mt19937 rng(769);
static std::normal_distribution<double> noise(0.0, 8.0);
static FILE *flog=nullptr, *ftrace=nullptr, *ftel=nullptr, *fev=nullptr;
static int pins[40];
static bool binPump=false; static uint64_t nextTrace=0;
static double hourLocal(){ time_t t=EPOCH0+(time_t)(g_ms/1000); struct tm tm; localtime_r(&t,&tm); return tm.tm_hour+tm.tm_min/60.0+tm.tm_sec/3600.0; }
static int ydayLocal(){ time_t t=EPOCH0+(time_t)(g_ms/1000); struct tm tm; localtime_r(&t,&tm); return tm.tm_yday; }
static double sunFactor(){ double h=hourLocal(); return (h>8&&h<16)? sin(M_PI*(h-8)/8.0):0; }
static double rawNoiseless(){ if(M.sensorInAir) return 2900; double s=std::min(1.0,std::max(0.0,M.Ws/1000.0)); return 2900-1600*s; }
static void step(double dt){
  double et=(5.0+33.0*sunFactor())/3600.0*dt;          // ~250 mL/day
  M.W=std::max(0.0,M.W-et);
  if(M.pump && M.R>300){ double q=20.0*dt; M.W+=q; M.R-=q; M.deliveredToday+=q; M.deliveredTotal+=q; binPump=true; }
  if(M.W>800){ double d=(M.W-800)*dt/600.0; M.W-=d; M.R+=d; } // drains back down
  M.Ws+=(M.W-M.Ws)*(1-exp(-dt/90.0));
  int yd=ydayLocal(); if(yd!=M.day){ M.day=yd; M.deliveredToday=0; }
}
static void trace(){
  while(g_ms>=nextTrace){
    double pct=std::min(100.0,M.Ws/10.0);
    if(ftrace) fprintf(ftrace,"%.1f,%.1f,%.1f,%.0f,%.2f,%d,%.1f,%.1f,%.3f\n",nextTrace/1000.0,M.W,M.Ws,rawNoiseless(),pct,binPump?1:0,M.R,M.deliveredToday,M.battV);
    binPump=M.pump; nextTrace+=5000;
  }
}
static void adv(uint64_t ms){
  while(ms){ uint64_t d=std::min<uint64_t>(ms,1000); step(d/1000.0); g_ms+=d; ms-=d; trace(); }
}
// Arduino API
SerialStub Serial, Serial2; EspClass ESP; TwoWire Wire; WiFiClass WiFi;
static bool lineStart=true;
void sim_log(const char* s){
  if(!flog) return;
  for(const char* p=s;*p;p++){ if(lineStart){ fprintf(flog,"[%9.1f s] ",g_ms/1000.0); lineStart=false; } fputc(*p,flog); if(*p=='\n') lineStart=true; }
}
void pinMode(int p,int m){ (void)p;(void)m; }
void digitalWrite(int p,int v){
  pins[p]=v;
  if(p==26){ bool on=v==HIGH; if(on!=M.pump){ M.pump=on; if(fev) fprintf(fev,"%.3f,%s,%.1f,%.1f\n",g_ms/1000.0,on?"pump_on":"pump_off",M.R,M.Ws/10.0); } }
}
int digitalRead(int p){
  if(p==27) return M.R<500? HIGH: LOW;      // float switch: LOW = water OK
  if(p==14) return HIGH;                    // no DHT in the sim
  return pins[p];
}
int analogRead(int p){ if(p==34){ double r=rawNoiseless()+noise(rng); return (int)std::max(0.0,std::min(4095.0,r)); } return 0; }
uint32_t analogReadMilliVolts(int){ return 0; }
void delay(uint32_t ms){ adv(ms); }
uint32_t millis(){ return (uint32_t)g_ms; }
uint32_t micros(){ return (uint32_t)(g_ms*1000ULL + (++g_tick)); }
// INA219 at 0x40
static uint8_t inaReg=0;
static double currentMa(){ return 60.0 + (M.pump?350.0:0.0) - 150.0*sunFactor(); }
uint8_t TwoWire::endTransmission(bool){ if(addr!=0x40) return 2; if(nw>=1) inaReg=buf[0]; return 0; }
uint8_t TwoWire::requestFrom(uint16_t a,uint8_t n){
  if(a!=0x40) return 0; rd=0; rn=2; uint16_t v=0;
  if(inaReg==0x01){ int s=(int)lround(currentMa()*10.0); s=std::max(-32768,std::min(32767,s)); v=(uint16_t)(int16_t)s; }
  else if(inaReg==0x02){ v=(uint16_t)(((uint16_t)(M.battV/0.004))<<3); }
  else v=0x399F;
  out[0]=v>>8; out[1]=v&0xFF; return n;
}
// Wi-Fi + MQTT
static uint64_t wifiBegin=0; static bool wifiOn=false;
void WiFiClass::begin(const char*,const char*,int){ wifiOn=true; wifiBegin=g_ms; }
int WiFiClass::status(){ return (wifiOn && g_ms-wifiBegin>=1200)? WL_CONNECTED: 0; }
bool PubSubClient::connect(const char*){ adv(250); return true; }
bool PubSubClient::publish(const char* t,const char* p,bool r){
  if(ftel) fprintf(ftel,"{\"t\":%.1f,\"topic\":\"%s\",\"retain\":%s,\"payload\":%s}\n",g_ms/1000.0,t,r?"true":"false",(p&&*p)?p:"null");
  adv(5); return true;
}
bool PubSubClient::subscribe(const char*){ return true; }
bool PubSubClient::loop(){ return true; }
// time() via --wrap=time
extern "C" time_t __wrap_time(time_t* t){ time_t v=EPOCH0+(time_t)(g_ms/1000); if(t) *t=v; return v; }
// ESP sleep / reset
static bool firstBoot=true; static uint64_t lightUs=0;
// power-on reset: RTC vars back to start values, Preferences kept
extern char __start_rtcmem[], __stop_rtcmem[];
static std::vector<char> rtcInit;
static void powerOnReset(){
  std::copy(rtcInit.begin(),rtcInit.end(),__start_rtcmem);
  firstBoot=true;
  sim_log("[SIM] power-on reset (RTC memory cleared, flash kept)\n");
}
esp_reset_reason_t esp_reset_reason(){ return firstBoot? ESP_RST_POWERON: ESP_RST_DEEPSLEEP; }
void esp_sleep_enable_timer_wakeup(uint64_t us){ lightUs=us; }
void esp_light_sleep_start(){ adv(lightUs/1000); }
struct DeepSleep { uint64_t us; };
static uint64_t sleepUs=0;
void esp_deep_sleep_start(){ throw DeepSleep{lightUs}; }

int main(int argc,char** argv){
  int sc=argc>1?atoi(argv[1]):1; std::string out=argc>2?argv[2]:"results";
  setenv("TZ","EST5EDT,M3.2.0,M11.1.0",1); tzset();
  double hours=36; double cap=400;
  switch(sc){
    case 1: M.W=M.Ws=300; hours=36; break;
    case 2: M.W=M.Ws=650; hours=12; break;
    case 3: M.W=M.Ws=100; M.R=560; hours=6; break;   // float trips during the first watering
    case 4: M.W=M.Ws=400; M.sensorInAir=true; hours=3; break;
    case 5: M.W=M.Ws=300; M.battV=3.35; hours=6; break;
    case 6: M.W=M.Ws=300; cap=0; hours=3; break;
    case 7: M.W=M.Ws=400; M.sensorInAir=true; hours=12; break;   // resets at 1.5 h and 11 h
  }
  rtcInit.assign(__start_rtcmem,__stop_rtcmem);
  std::vector<uint64_t> resets; if(sc==7) resets={5400000ULL,39600000ULL};
  auto& st=Preferences::store();
  st["plant/rawDry"]=2900; st["plant/rawWet"]=1300; st["plant/pRate"]=20; st["plant/cap"]=cap;
  std::string pre=out+"/s"+std::to_string(sc);
  flog=fopen((pre+"_serial.log").c_str(),"w"); ftrace=fopen((pre+"_trace.csv").c_str(),"w"); ftel=fopen((pre+"_telemetry.jsonl").c_str(),"w"); fev=fopen((pre+"_pump_events.csv").c_str(),"w");
  fprintf(ftrace,"t_s,soil_ml,sensor_ml,raw_adc,moisture_pct,pump,reservoir_ml,delivered_today_ml,batt_v\n");
  fprintf(fev,"t_s,event,reservoir_ml,moisture_pct\n");
  M.day=ydayLocal(); trace();
  uint64_t end=(uint64_t)(hours*3600000.0); int wakes=0;
  while(g_ms<end){
    try { setup(); loop(); }
    catch(DeepSleep& d){
      wakes++; firstBoot=false; uint64_t ms=d.us/1000; if(g_ms+ms>end) ms=end-g_ms;
      if(!resets.empty() && g_ms+ms>=resets.front()){ adv(resets.front()-g_ms); resets.erase(resets.begin()); powerOnReset(); }
      else adv(ms);
    }
  }
  fprintf(stderr,"scenario %d: %d wakes, %.1f h, delivered %.0f mL\n",sc,wakes,g_ms/3600000.0,M.deliveredTotal);
  fclose(flog); fclose(ftrace); fclose(ftel); fclose(fev);
  return 0;
}
