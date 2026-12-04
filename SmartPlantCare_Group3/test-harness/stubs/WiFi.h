#pragma once
#include "Arduino.h"
#define WL_CONNECTED 3
#define WIFI_STA 1
#define WIFI_OFF 0
struct WiFiClass { void mode(int){} void begin(const char*,const char*,int=0); int status(); void disconnect(bool){} };
extern WiFiClass WiFi;
class WiFiClient {}; 
