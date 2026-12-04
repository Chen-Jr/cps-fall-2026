#pragma once
// test harness only: dummy values, no real logins. Feature switches come from build.sh (-D flags).
#define WIFI_SSID "sim"
#define WIFI_PASS "sim"
#define WIFI_CHANNEL 0
#define MQTT_HOST "sim"
#define MQTT_PORT 1883
#define MQTT_USER ""
#define MQTT_PASS ""
#define USE_TLS 0
#define PLANT_ID "pot01"
#ifndef DHT_TYPE
#define DHT_TYPE 11
#endif
#ifndef HAS_SOIL_PROBE
#define HAS_SOIL_PROBE 0
#endif
#ifndef HAS_DOSING_PUMP
#define HAS_DOSING_PUMP 0
#endif
#ifndef ALLOW_SIM_BATT
#define ALLOW_SIM_BATT 0
#endif
