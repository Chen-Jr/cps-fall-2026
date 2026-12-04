// minimal Arduino/ESP32 stubs for the PC sim
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cmath>
#include <string>
#include <map>
#include <ctime>
#include <cstdarg>
#include <algorithm>
#include <climits>
#include "plant_model.h"
using std::isnan; typedef uint8_t byte;
#define RTC_DATA_ATTR __attribute__((section("rtcmem")))   // own section so sim.cpp can reset it
#define HIGH 1
#define LOW 0
#define INPUT 0x01
#define OUTPUT 0x03
#define INPUT_PULLUP 0x05
#define HEX 16
#define ADC_11db 3
#define SERIAL_8N1 0
using std::min; using std::max;
template<class T,class L,class H> auto constrain(T x,L lo,H hi)->T{ return x<(T)lo?(T)lo:(x>(T)hi?(T)hi:x); }
class String {
public: std::string s;
  String(){} String(const char* c):s(c?c:""){} String(const std::string& x):s(x){}
  String(char c):s(1,c){}
  String(int v){s=std::to_string(v);} String(unsigned v){s=std::to_string(v);} String(long v){s=std::to_string(v);} String(unsigned long v){s=std::to_string(v);}
  String(uint32_t v,int base){char b[16];snprintf(b,16,base==16?"%x":"%u",v);s=b;}
  String(float v,int d=2){char b[32];snprintf(b,32,"%.*f",d,v);s=b;} String(double v,int d=2){char b[32];snprintf(b,32,"%.*f",d,v);s=b;}
  const char* c_str() const {return s.c_str();} size_t length() const {return s.size();}
  bool endsWith(const char* e) const {size_t n=strlen(e);return s.size()>=n && s.compare(s.size()-n,n,e)==0;}
  bool operator==(const String& o) const {return s==o.s;} String& operator+=(const String& o){s+=o.s;return *this;}
  friend String operator+(const String& a,const String& b){return String(a.s+b.s);}
  friend String operator+(const String& a,const char* b){return String(a.s+b);}
  friend String operator+(const char* a,const String& b){return String(std::string(a)+b.s);}
  // ArduinoJson writer support
  size_t write(uint8_t c){s+=(char)c;return 1;} size_t write(const uint8_t* b,size_t n){s.append((const char*)b,n);return n;}
  bool concat(const char* c,size_t n){s.append(c,n);return true;} bool concat(const char* c){if(c) s+=c;return true;} bool concat(char c){s+=c;return true;}
  char operator[](size_t i) const {return s[i];}
};
struct SerialStub {
  void begin(int){} void flush(){}
  void printf(const char* f,...){ va_list a; va_start(a,f); char b[1024]; vsnprintf(b,sizeof b,f,a); va_end(a); sim_log(b);}
  void println(const char* s){ sim_log(s); sim_log("\n"); } void println(const String& s){ println(s.c_str()); }
  void write(const uint8_t*,size_t){} int available(){return 0;} int read(){return -1;} void end(){}
  void begin(int,int,int,int){}
};
extern SerialStub Serial, Serial2;
void pinMode(int,int); void digitalWrite(int,int); int digitalRead(int);
int analogRead(int); uint32_t analogReadMilliVolts(int); inline void analogReadResolution(int){} inline void analogSetPinAttenuation(int,int){}
void delay(uint32_t); uint32_t millis(); uint32_t micros();
struct EspClass { uint64_t getEfuseMac(){return 0x1234abcdULL;} }; extern EspClass ESP;
