// copy to secrets.h and fill in (secrets.h is gitignored)
#pragma once

// 2.4 GHz wifi or a phone hotspot (eduroam won't work)
#define WIFI_SSID     "your-wifi-name"
#define WIFI_PASS     "your-wifi-password"
#define WIFI_CHANNEL  0              // 0 = scan

// optional static IP, saves ~1 s per wake. pick one outside the DHCP range
// #define WIFI_STATIC_IP "192.168.1.60"
// #define WIFI_GATEWAY   "192.168.1.1"
// #define WIFI_SUBNET    "255.255.255.0"
// #define WIFI_DNS       "192.168.1.1"

// server: Node-RED on a laptop on the same wifi (or phone hotspot). MQTT_HOST is the laptop's IP,
// the port is 1883, no user and no password, no TLS. give the laptop a fixed IP in the router.
#define MQTT_HOST     "192.168.1.50"
#define MQTT_PORT     1883
#define MQTT_USER     ""
#define MQTT_PASS     ""
#define USE_TLS       0

// only for a cloud server later (not used so far): host, port 8883, user, password and USE_TLS 1

#define PLANT_ID      "pot01"        // topics are plants/<PLANT_ID>/...

// optional parts (INA219, BH1750, BME280 and the DHT are auto detected)
#define DHT_TYPE         11          // 11 or 22
#define HAS_SOIL_PROBE   0           // RS485 EC/NPK probe
#define HAS_DOSING_PUMP  0           // nutrient pump

// bench only: {"sim_batt_v": 3.30} on plants/<id>/cmd fakes the battery
// (0 or a reset turns it off). put back to 0 before the plant goes in!
#define ALLOW_SIM_BATT   0

#define SIMULATION    0              // 1 in Wokwi
