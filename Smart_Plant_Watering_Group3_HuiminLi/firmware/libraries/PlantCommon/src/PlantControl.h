#pragma once
#include "PlantTypes.h"

namespace plant {
enum class Phase : uint8_t { Idle, Waiting, Extended, Fault, Unknown };
enum class Action : uint8_t { None, Pulse, Release };
struct Decision { Action action; uint32_t pulseMs; const char* reason; };

class Controller {
 public:
  void restore(uint32_t usedMs, uint16_t pulses, bool interrupted);
  bool arm(const Config& c, uint32_t now);
  void disarm();
  Decision evaluate(const Config& c, float m, float temp, float rh, bool fresh,
                    uint32_t now, uint32_t sampleId, uint32_t usedMs, uint16_t pulses);
  void dispatched(float baseline, uint32_t now, uint32_t soakMs);
  void completed(uint32_t now);
  void fail(const char* reason);
  void unknown(const char* reason);
  Phase phase() const { return phase_; }
  const char* reason() const { return reason_; }
  bool isArmed() const { return armed_; }

 private:
  bool armed_ = false, episode_ = false, pending_ = false, seen_ = false;
  bool haveObservation_ = false, haveBaseline_ = false;
  Phase phase_ = Phase::Idle;
  const char* reason_ = "Disarmed";
  uint8_t lowCount_ = 0;
  uint32_t sample_ = 0, observedAt_ = 0, waitAt_ = 0, soakMs_ = 0;
  float baseline_ = 0;
};
}
