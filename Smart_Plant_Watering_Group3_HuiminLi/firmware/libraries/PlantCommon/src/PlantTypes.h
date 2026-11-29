#pragma once
#include <stdint.h>
#include <stddef.h>

namespace plant {
constexpr uint32_t MAGIC = 0x504C4E54;
constexpr uint16_t PROTOCOL = 4;
constexpr uint16_t SOIL_ADC_MAX = 4095;
constexpr uint32_t HARD_MAX_PULSE_MS = 5000;
constexpr uint32_t COMMAND_TTL_MS = 10000;
constexpr uint8_t MAX_NODES = 4;
enum class Kind : uint8_t { Status, Config, Arm, Stop, Pulse, Release, ConfigureNewEpisode, ManualPulse };
inline bool isDose(Kind kind) { return kind==Kind::Pulse || kind==Kind::ManualPulse; }
enum class Result : uint8_t { Idle, Applied, Armed, Stopped, Running, Done, Rejected, Fault };
enum Flags : uint16_t { SoilValid = 1, WaterPresent = 2, NodeArmed = 4, PumpOn = 8, StorageOk = 16, SoilFiltered = 32 };

// Soil values use ADC counts; lower means wetter. Keep layout for existing NVS records.
struct Config {
  uint32_t version = 1;
  char name[24] = "Desk plant";
  uint8_t enabled = 1;
  uint8_t calibrated = 0; // 0: thresholds unset; 2: ADC thresholds set; 1: legacy index.
  uint16_t dryRaw = 0, wetRaw = 0; // Reserved legacy fields, unused for ADC control.
  float low = 0, target = 0, noise = 8; // Start above low; stop at/below target.
  uint32_t pulseMs = 0, minPulseMs = 0, maxPulseMs = 0;
  uint32_t observationMs = 900000, soakMs = 900000, extraWaitMs = 900000, maxAgeMs = 10000;
  uint16_t maxPulses = 3;
  uint32_t maxEpisodeMs = 0;
  float coolTemp = 15, highRh = 80;
  uint32_t conservativePulseMs = 0, conservativeSoakMs = 1800000;
};

// Both boards use the same target ABI. Zero initialize packets.
struct Packet {
  uint32_t magic = MAGIC;
  uint16_t protocol = PROTOCOL;
  Kind kind = Kind::Status;
  uint8_t nodeId = 1;
  uint32_t boot = 0;
  uint64_t sequence = 0;
  uint32_t configVersion = 0, uptimeMs = 0, expiresMs = 0;
  uint32_t sample = 0, soilAgeMs = UINT32_MAX;
  uint16_t rawSoil = 0, flags = 0;
  uint32_t pulseMs = 0, usedMs = 0;
  uint16_t pulses = 0;
  Result result = Result::Idle;
  uint8_t filterCount = 0;
  float filteredSoil = 0;
  Config config{};
};
static_assert(sizeof(Packet) <= 250, "ESP NOW v1 payload limit");
inline bool elapsed(uint32_t now, uint32_t since, uint32_t interval) { return uint32_t(now - since) >= interval; }
inline bool future(uint32_t deadline, uint32_t now) { return int32_t(deadline - now) > 0; }
bool validateConfig(const Config& c, bool forArming = false);
bool migrateLegacySoilConfig(Config& c);
float moisture(float raw, const Config& c);
const char* resultName(Result r);
}
