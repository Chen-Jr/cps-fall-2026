// Settings for the Wokwi simulator. The real board uses its own secrets.h.
#pragma once

#define WIFI_SSID     "Wokwi-GUEST"  // Wokwi's built-in open access point
#define WIFI_PASS     ""
#define WIFI_CHANNEL  6              // skips the scan, saves about 4 s per wake

// Public test broker: anyone can read these topics, so don't send anything private.
// The simulator stays off the group's cloud server so its data never mixes with pot01.
#define MQTT_HOST     "broker.hivemq.com"
#define MQTT_PORT     1883
#define MQTT_USER     ""
#define MQTT_PASS     ""
#define USE_TLS       0

#define PLANT_ID      "sim-pot-7f3a" // change the suffix so you don't collide with other users

#define SIMULATION      1            // 20 s wakes, short soak, no RS485 probe
#define SIM_DEEP_SLEEP  0            // 1 = try real deep sleep in the simulator
#ifndef DHT_TYPE
#define DHT_TYPE        22           // Wokwi has a DHT22 part only; the real pot uses a DHT11 (11)
#endif
