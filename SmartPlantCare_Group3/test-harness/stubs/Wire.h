#pragma once
#include "Arduino.h"
class TwoWire { uint8_t addr=0, reg=0; int nw=0; uint8_t buf[3]; int rd=0, rn=0; uint8_t out[2];
public: void begin(int,int){} void end(){}
  void beginTransmission(uint8_t a){addr=a;nw=0;}
  size_t write(uint8_t b){ if(nw<3) buf[nw]=b; nw++; return 1;}
  uint8_t endTransmission(bool stop=true);
  uint8_t requestFrom(uint16_t a,uint8_t n); uint8_t requestFrom(uint8_t a,uint8_t n){return requestFrom((uint16_t)a,n);}
  int read(){ return rd<rn? out[rd++] : 0; }
};
extern TwoWire Wire;
