#pragma once
#include <stdint.h>

// Copy to PlantCloudLocal.h and enter credentials locally before uploading Hub.
// Use the MQTT user created in EMQX, not the EMQX console account password.
namespace plant { namespace cloudconfig {
constexpr bool ENABLED = true;
constexpr char WIFI_SSID[] = "YOUR_2_4_GHZ_WIFI";
constexpr char WIFI_PASSWORD[] = "YOUR_WIFI_PASSWORD";
constexpr char MQTT_USERNAME[] = "plant_hub";
constexpr char MQTT_PASSWORD[] = "YOUR_MQTT_PASSWORD";
constexpr char MQTT_HOST[] = "bb02f0a4.ala.us-east-1.emqxsl.com";
constexpr uint16_t MQTT_PORT = 8883;
constexpr char TOPIC_PREFIX[] = "plants/desk1";
} }
