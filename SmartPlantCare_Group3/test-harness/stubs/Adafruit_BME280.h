#pragma once
#include "Arduino.h"
// test harness version: answers come from the harness (hooks defined in harness.cpp)
bool h_bme_begin(uint8_t addr); int h_bme_id(); float h_bme_t(); float h_bme_h(); float h_bme_p();
class Adafruit_BME280 { public: enum {MODE_FORCED,SAMPLING_X1,FILTER_OFF};
  bool begin(uint8_t a){return h_bme_begin(a);} int sensorID(){return h_bme_id();} void setSampling(int,int,int,int,int){} void takeForcedMeasurement(){}
  float readTemperature(){return h_bme_t();} float readHumidity(){return h_bme_h();} float readPressure(){return h_bme_p();} };
