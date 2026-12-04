#pragma once
#include "Arduino.h"
class Adafruit_BME280 { public: enum {MODE_FORCED,SAMPLING_X1,FILTER_OFF};
  bool begin(uint8_t){return false;} int sensorID(){return 0;} void setSampling(int,int,int,int,int){} void takeForcedMeasurement(){}
  float readTemperature(){return NAN;} float readHumidity(){return NAN;} float readPressure(){return NAN;} };
