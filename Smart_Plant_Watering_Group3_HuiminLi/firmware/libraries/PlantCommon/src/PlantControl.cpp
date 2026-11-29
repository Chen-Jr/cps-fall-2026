#include "PlantControl.h"
#include <cmath>
#include <cstring>
#include <algorithm>

namespace plant {
namespace {
constexpr uint32_t DAY_MS = 86400000;
bool finiteRange(float value, float low, float high) {
  return std::isfinite(value) && value >= low && value <= high;
}
bool interval(uint32_t value) { return value >= 1000 && value <= DAY_MS; }
}

bool validateConfig(const Config& c, bool forArming) {
  if (!c.version || !c.name[0] || !std::memchr(c.name, '\0', sizeof(c.name)) ||
      c.enabled > 1 || (c.calibrated!=0 && c.calibrated!=2) || !finiteRange(c.low, 0, SOIL_ADC_MAX-1) ||
      !finiteRange(c.target, 0, SOIL_ADC_MAX-1) ||
      !finiteRange(c.noise, 0.001f, SOIL_ADC_MAX-1) ||
      !finiteRange(c.coolTemp, -40, 125) || !finiteRange(c.highRh, 0, 100) ||
      !interval(c.observationMs) || !interval(c.soakMs) || !interval(c.extraWaitMs) ||
      !interval(c.conservativeSoakMs) || c.conservativeSoakMs < c.soakMs ||
      c.maxAgeMs < 100 || c.maxAgeMs > COMMAND_TTL_MS ||
      !c.maxPulses || c.maxPulses > 100) return false;
  const bool thresholdsValid=c.target>0 && c.low>c.target;
  if ((c.calibrated==2 && !thresholdsValid) ||
      (c.calibrated==0 && !thresholdsValid && (c.low!=0 || c.target!=0))) return false;
  const bool hasPulse = c.pulseMs || c.minPulseMs || c.maxPulseMs || c.maxEpisodeMs || c.conservativePulseMs;
  if (c.calibrated || hasPulse || forArming) {
    if (!c.minPulseMs || c.minPulseMs > c.pulseMs || c.pulseMs > c.maxPulseMs ||
        c.maxPulseMs > HARD_MAX_PULSE_MS || !c.conservativePulseMs ||
        c.conservativePulseMs > c.pulseMs || c.maxEpisodeMs < c.pulseMs ||
        c.maxEpisodeMs > uint32_t(c.maxPulses) * c.maxPulseMs) return false;
  }
  return !forArming || (c.enabled && c.calibrated==2);
}

bool migrateLegacySoilConfig(Config& c) {
  const bool legacy=c.calibrated==1 || (c.calibrated==0 && c.low<c.target);
  if(!legacy || c.version==UINT32_MAX) return false;
  ++c.version;c.calibrated=0;c.low=0;c.target=0;c.noise=8;c.dryRaw=0;c.wetRaw=0;
  return true;
}

float moisture(float raw, const Config&) {
  // Compatibility name: direct sensor counts, without calibration or normalization.
  return std::isfinite(raw) && raw>0 && raw<SOIL_ADC_MAX ? raw : NAN;
}

const char* resultName(Result r) {
  switch (r) {
    case Result::Idle: return "Idle";
    case Result::Applied: return "Applied";
    case Result::Armed: return "Armed";
    case Result::Stopped: return "Stopped";
    case Result::Running: return "Running";
    case Result::Done: return "Done";
    case Result::Rejected: return "Rejected";
    case Result::Fault: return "Fault";
  }
  return "Invalid";
}

void Controller::restore(uint32_t usedMs, uint16_t pulses, bool interrupted) {
  *this = Controller{};
  if (usedMs || pulses || interrupted) unknown("Preserved episode requires fresh target confirmation");
}

bool Controller::arm(const Config& c, uint32_t) {
  if (phase_ == Phase::Fault || phase_ == Phase::Unknown || !validateConfig(c, true)) return false;
  armed_ = true;
  lowCount_ = 0;
  haveObservation_ = false;
  reason_ = episode_ ? "Episode retained" : "Awaiting two low observations";
  return true;
}

void Controller::disarm() {
  armed_ = false;
  lowCount_ = 0;
  haveObservation_ = false;
  reason_ = "Disarmed";
}

void Controller::fail(const char* reason) {
  armed_ = false;
  pending_ = false;
  phase_ = Phase::Fault;
  reason_ = reason;
}

void Controller::unknown(const char* reason) {
  fail(reason);
  phase_ = Phase::Unknown;
}

void Controller::dispatched(float baseline, uint32_t now, uint32_t soakMs) {
  episode_ = true;
  pending_ = true;
  haveBaseline_ = true;
  baseline_ = baseline;
  soakMs_ = soakMs;
  waitAt_ = now;
  phase_ = Phase::Waiting;
  reason_ = "Awaiting pump result";
}

void Controller::completed(uint32_t now) {
  pending_ = false;
  waitAt_ = now;
  phase_ = Phase::Waiting;
  reason_ = "Soaking with pump OFF";
}

Decision Controller::evaluate(const Config& c, float m, float temp, float rh, bool fresh,
                              uint32_t now, uint32_t sampleId, uint32_t usedMs, uint16_t pulses) {
  auto hold = [this](const char* text) -> Decision { reason_ = text; return {Action::None, 0, reason_}; };
  if (pending_) return {Action::None, 0, reason_};
  if (!validateConfig(c, true)) {
    armed_ = false;
    lowCount_ = 0;
    return hold("Set valid ADC start and stop thresholds before arming");
  }
  if (!fresh || !std::isfinite(m) || m<=0 || m>=SOIL_ADC_MAX || !finiteRange(temp, -40, 125) || !finiteRange(rh, 0, 100)) {
    lowCount_ = 0;
    haveObservation_ = false;
    return hold("Fresh soil and air readings required");
  }
  if (seen_ && sample_ == sampleId) return {Action::None, 0, reason_};
  seen_ = true;
  sample_ = sampleId;

  // A wet transient during redistribution cannot finish an episode or release its budget.
  // Evaluate both target attainment and exhausted budgets after the applicable wait.
  if (phase_ == Phase::Waiting || phase_ == Phase::Extended) {
    const uint32_t wait = phase_ == Phase::Extended ? c.extraWaitMs : soakMs_;
    if (!elapsed(now, waitAt_, wait)) return hold("Soaking with pump OFF");
  }

  // Confirming the target takes precedence over response noise and exhausted budgets.
  if (m <= c.target) {
    const bool release = episode_ || usedMs || pulses || phase_ == Phase::Fault || phase_ == Phase::Unknown;
    episode_ = false;
    haveBaseline_ = false;
    lowCount_ = 0;
    haveObservation_ = false;
    phase_ = Phase::Idle;
    reason_ = "Target reached; pump OFF";
    return {release ? Action::Release : Action::None, 0, reason_};
  }
  if (phase_ == Phase::Fault || phase_ == Phase::Unknown) return {Action::None, 0, reason_};
  if (!armed_) return hold("Disarmed");
  if (pulses >= c.maxPulses || usedMs >= c.maxEpisodeMs) {
    fail("Episode limit reached");
    return {Action::None, 0, reason_};
  }

  if (phase_ == Phase::Waiting || phase_ == Phase::Extended) {
    if (!haveBaseline_) { unknown("Missing feedback baseline"); return {Action::None, 0, reason_}; }
    if (baseline_ - m <= c.noise) {
      if (phase_ == Phase::Extended) fail("Soil response below noise after bounded wait");
      else {
        phase_ = Phase::Extended;
        waitAt_ = now;
        reason_ = "One extra observation wait; pump OFF";
      }
      return {Action::None, 0, reason_};
    }
  } else if (!episode_) {
    if (haveObservation_ && !elapsed(now, observedAt_, c.observationMs)) return {Action::None, 0, reason_};
    haveObservation_ = true;
    observedAt_ = now;
    if (m <= c.low) { lowCount_ = 0; return hold("Soil ADC below the dry-start threshold"); }
    if (++lowCount_ < 2) return hold("Awaiting second dry ADC observation");
    episode_ = true;
  }

  const bool conservative = temp <= c.coolTemp && rh >= c.highRh;
  uint32_t pulse = std::min(c.pulseMs, c.maxPulseMs);
  if (conservative) pulse = std::min(pulse, c.conservativePulseMs);
  pulse = std::min(pulse, c.maxEpisodeMs - usedMs);
  if (pulse < c.minPulseMs) return hold("Available pulse below measured repeatable minimum");
  reason_ = "Bounded feedback pulse requested";
  return {Action::Pulse, pulse, reason_};
}
}
