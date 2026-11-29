#pragma once
#include <stdint.h>

// Private credentials are generated locally and are not part of source bundles.
#if __has_include("PlantCloudLocal.h")
#include "PlantCloudLocal.h"
#else
namespace plant { namespace cloudconfig {
constexpr bool ENABLED = false;
constexpr char WIFI_SSID[] = "";
constexpr char WIFI_PASSWORD[] = "";
constexpr char MQTT_USERNAME[] = "";
constexpr char MQTT_PASSWORD[] = "";
constexpr char MQTT_HOST[] = "bb02f0a4.ala.us-east-1.emqxsl.com";
constexpr uint16_t MQTT_PORT = 8883;
constexpr char TOPIC_PREFIX[] = "plants/desk1";
} }
#endif
