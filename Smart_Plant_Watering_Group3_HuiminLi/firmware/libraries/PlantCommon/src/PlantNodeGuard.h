#pragma once
#include "PlantTypes.h"
#include <cmath>

namespace plant {
// Snapshot local inputs immediately before command admission. No flash or GPIO access.
struct NodeState {
  uint32_t boot = 0;
  uint64_t sequence = 0;
  uint32_t usedMs = 0;
  uint16_t pulses = 0;
  bool armed = false, pumping = false, interrupted = false;
  bool waterPresent = false, soilFresh = false;
  uint16_t rawSoil = 0;
  uint32_t lastPulseEnd = 0;
};

// Explicit operator Save starts a new generation; ordinary Config never resets dosing.
template<class Journal> bool configureNewEpisode(const Packet& p, Journal& journal,
                                                const NodeState& s, uint32_t now) {
  if(p.kind!=Kind::ConfigureNewEpisode || p.magic!=MAGIC || p.protocol!=PROTOCOL ||
     !s.boot || p.boot!=s.boot || p.sequence<=journal.sequence || s.pumping ||
     journal.result==Result::Running || !future(p.expiresMs,now) ||
     uint32_t(p.expiresMs-now)>COMMAND_TTL_MS || !validateConfig(p.config) ||
     p.config.version!=p.configVersion || p.configVersion<=journal.config.version) return false;
  journal.config=p.config;journal.sequence=p.sequence;
  journal.usedMs=0;journal.pulses=0;journal.result=Result::Applied;
  return true;
}

inline bool newEpisodeConfirmed(const Packet& p, uint32_t boot, uint64_t sequence, uint32_t version) {
  return p.kind==Kind::Status && p.magic==MAGIC && p.protocol==PROTOCOL &&
    p.boot==boot && p.sequence==sequence && p.configVersion==version &&
    p.result==Result::Applied && (p.flags&StorageOk) && !(p.flags&(PumpOn|NodeArmed)) &&
    p.usedMs==0 && p.pulses==0;
}

inline bool staleStatus(const Packet& p, const Packet& previous) {
  return p.boot==previous.boot && (p.sequence<previous.sequence ||
    int32_t(p.uptimeMs-previous.uptimeMs)<0);
}

inline bool currentCommand(const Packet& p, const Config& c, const NodeState& s, uint32_t now) {
  return p.magic == MAGIC && p.protocol == PROTOCOL && s.boot != 0 &&
         p.sequence > s.sequence && p.boot == s.boot && p.configVersion == c.version &&
         future(p.expiresMs, now) && uint32_t(p.expiresMs - now) <= COMMAND_TTL_MS &&
         validateConfig(c, p.kind!=Kind::ManualPulse);
}

inline bool pulseAllowed(const Packet& p, const Config& c, const NodeState& s, uint32_t now) {
  if (!isDose(p.kind) || !currentCommand(p, c, s, now) ||
      s.pumping || s.interrupted || !s.waterPresent) return false;
  if(p.kind==Kind::ManualPulse) {
    // Operator delivery test: automatic control must be disarmed. No soil/soak trigger.
    if(s.armed) return false;
  } else {
    if(!s.armed || !s.soilFresh) return false;
    const float measured = moisture(s.rawSoil, c);
    if (!std::isfinite(measured) || measured <= c.target ||
        (s.pulses != 0 && !elapsed(now, s.lastPulseEnd, c.soakMs))) return false;
  }
  return c.minPulseMs > 0 && p.pulseMs >= c.minPulseMs && p.pulseMs <= c.maxPulseMs &&
         p.pulseMs <= c.pulseMs && p.pulseMs <= HARD_MAX_PULSE_MS &&
         s.pulses < c.maxPulses && s.usedMs <= c.maxEpisodeMs &&
         p.pulseMs <= c.maxEpisodeMs - s.usedMs;
}

inline bool releaseAllowed(const Packet& p, const Config& c, const NodeState& s, uint32_t now) {
  if (p.kind != Kind::Release || !currentCommand(p, c, s, now) ||
      s.pumping || !s.soilFresh) return false;
  const float measured = moisture(s.rawSoil, c);
  return std::isfinite(measured) && measured <= c.target;
}
}
