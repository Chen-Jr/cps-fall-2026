#pragma once
#include "Arduino.h"
bool h_bh_begin(); float h_bh_lux();
class BH1750 { public: enum {ONE_TIME_HIGH_RES_MODE}; BH1750(uint8_t){} bool begin(int){return h_bh_begin();} float readLightLevel(){return h_bh_lux();} };
