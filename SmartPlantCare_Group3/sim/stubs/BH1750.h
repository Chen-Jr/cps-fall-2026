#pragma once
#include "Arduino.h"
class BH1750 { public: enum {ONE_TIME_HIGH_RES_MODE}; BH1750(uint8_t){} bool begin(int){return false;} float readLightLevel(){return NAN;} };
