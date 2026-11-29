#pragma once
#include <stdint.h>
// Generated private file is excluded from source bundles and version control.
#if __has_include("PlantSecretsLocal.h")
#include "PlantSecretsLocal.h"
#else
namespace plant { namespace secrets {
constexpr bool PROVISIONED = false;
constexpr char AP_SSID[] = "Plant-MVP-Setup";
constexpr char AP_PASSWORD[] = "SetupOnly-ChangeMe";
constexpr uint8_t CHANNEL = 1, NODE_ID = 1;
constexpr uint8_t HUB_MAC[6] = {}, NODE_MAC[6] = {}, PMK[16] = {}, LMK[16] = {};
} }
#endif
