#include "PlantNodeGuard.h"
#include <cstdio>
#include <cstdlib>
#include <limits>
using namespace plant;
static int checks = 0;
#define CHECK(x) do { ++checks; if (!(x)) { std::fprintf(stderr,"FAIL line %d: %s\n",__LINE__,#x); std::exit(1); } } while (0)
static Config calibrated() {
  Config c; c.calibrated=2; c.low=2700; c.target=2550; c.noise=20;
  c.pulseMs=200; c.minPulseMs=100; c.maxPulseMs=300;
  c.observationMs=c.soakMs=c.extraWaitMs=1000;
  c.conservativePulseMs=100; c.conservativeSoakMs=2000;
  c.maxEpisodeMs=600; c.maxPulses=3;
  return c;
}
int main() {
  Config c=calibrated(); NodeState s{};
  s.boot=17; s.sequence=9; s.armed=true; s.waterPresent=true;
  s.soilFresh=true; s.rawSoil=2800;
  const uint32_t now=10000;
  Packet p{}; p.kind=Kind::Pulse; p.boot=s.boot; p.sequence=10;
  p.configVersion=c.version; p.expiresMs=now+1000; p.pulseMs=200;
  CHECK(pulseAllowed(p,c,s,now));
  NodeState original=s;
  CHECK(s.sequence==original.sequence && s.usedMs==original.usedMs && s.pulses==original.pulses);
  auto bad=p; bad.magic=0; CHECK(!pulseAllowed(bad,c,s,now));
  bad=p; ++bad.protocol; CHECK(!pulseAllowed(bad,c,s,now));
  bad=p; bad.kind=Kind::Arm; CHECK(!pulseAllowed(bad,c,s,now));
  bad=p; bad.sequence=0; CHECK(!pulseAllowed(bad,c,s,now));
  bad=p; bad.sequence=s.sequence; CHECK(!pulseAllowed(bad,c,s,now));
  bad=p; bad.sequence=s.sequence-1; CHECK(!pulseAllowed(bad,c,s,now));
  bad=p; ++bad.boot; CHECK(!pulseAllowed(bad,c,s,now));
  bad=p; ++bad.configVersion; CHECK(!pulseAllowed(bad,c,s,now));
  bad=p; bad.expiresMs=now; CHECK(!pulseAllowed(bad,c,s,now));
  bad=p; bad.expiresMs=now-1; CHECK(!pulseAllowed(bad,c,s,now));
  bad=p; bad.expiresMs=now+COMMAND_TTL_MS+1; CHECK(!pulseAllowed(bad,c,s,now));
  bad=p; bad.expiresMs=now+COMMAND_TTL_MS; CHECK(pulseAllowed(bad,c,s,now));
  auto state=s; state.boot=0; bad=p; bad.boot=0; CHECK(!pulseAllowed(bad,c,state,now));
  state=s; state.armed=false; CHECK(!pulseAllowed(p,c,state,now));
  state=s; state.pumping=true; CHECK(!pulseAllowed(p,c,state,now));
  state=s; state.interrupted=true; CHECK(!pulseAllowed(p,c,state,now));
  state=s; state.waterPresent=false; CHECK(!pulseAllowed(p,c,state,now));
  state=s; state.soilFresh=false; CHECK(!pulseAllowed(p,c,state,now));
  state=s; state.rawSoil=UINT16_MAX; CHECK(!pulseAllowed(p,c,state,now));
  state=s; state.rawSoil=2550; CHECK(!pulseAllowed(p,c,state,now)); // Target attained.
  state=s; state.rawSoil=2400; CHECK(!pulseAllowed(p,c,state,now));
  auto config=c; config.calibrated=0; CHECK(!pulseAllowed(p,config,s,now));
  config=c; config.enabled=0; CHECK(!pulseAllowed(p,config,s,now));
  config=c; config.low=config.target; CHECK(!pulseAllowed(p,config,s,now));
  config=c; config.target=std::numeric_limits<float>::quiet_NaN(); CHECK(!pulseAllowed(p,config,s,now));
  bad=p; bad.pulseMs=0; CHECK(!pulseAllowed(bad,c,s,now));
  bad=p; bad.pulseMs=99; CHECK(!pulseAllowed(bad,c,s,now));
  bad=p; bad.pulseMs=201; CHECK(!pulseAllowed(bad,c,s,now));
  bad=p; bad.pulseMs=HARD_MAX_PULSE_MS+1; CHECK(!pulseAllowed(bad,c,s,now));
  state=s; state.pulses=c.maxPulses; CHECK(!pulseAllowed(p,c,state,now));
  state=s; state.usedMs=UINT32_MAX; CHECK(!pulseAllowed(p,c,state,now));
  state=s; state.usedMs=c.maxEpisodeMs+1; CHECK(!pulseAllowed(p,c,state,now));
  state=s; state.pulses=1; state.lastPulseEnd=now-c.soakMs; state.usedMs=400;
  CHECK(pulseAllowed(p,c,state,now)); // Exact remaining budget and exact soak.
  ++state.usedMs; CHECK(!pulseAllowed(p,c,state,now));
  state.usedMs=400; ++state.lastPulseEnd; CHECK(!pulseAllowed(p,c,state,now));
  const uint32_t wrapNow=50;
  state=s; state.pulses=1; state.lastPulseEnd=UINT32_MAX-949;
  bad=p; bad.expiresMs=wrapNow+1000;
  CHECK(pulseAllowed(bad,c,state,wrapNow)); // Soak spans millis rollover.
  state.lastPulseEnd=UINT32_MAX-948; CHECK(!pulseAllowed(bad,c,state,wrapNow));
  state=s; bad=p; bad.expiresMs=49;
  CHECK(pulseAllowed(bad,c,state,UINT32_MAX-50)); // Deadline spans rollover.
  bad.expiresMs=UINT32_MAX-51; CHECK(!pulseAllowed(bad,c,state,UINT32_MAX-50));
  Packet release=p; release.kind=Kind::Release;
  CHECK(!releaseAllowed(release,c,s,now)); // Dry soil cannot clear counters.
  state=s; state.rawSoil=2550; state.usedMs=600; state.pulses=3;
  state.armed=false; state.interrupted=true; state.waterPresent=false;
  CHECK(releaseAllowed(release,c,state,now)); // Wet recovery does not need another pump run.
  state.pumping=true; CHECK(!releaseAllowed(release,c,state,now));
  state.pumping=false; state.soilFresh=false; CHECK(!releaseAllowed(release,c,state,now));
  state.soilFresh=true; state.rawSoil=UINT16_MAX; CHECK(!releaseAllowed(release,c,state,now));
  state.rawSoil=2550; bad=release; bad.sequence=s.sequence; CHECK(!releaseAllowed(bad,c,state,now));
  bad=release; ++bad.boot; CHECK(!releaseAllowed(bad,c,state,now));
  bad=release; ++bad.configVersion; CHECK(!releaseAllowed(bad,c,state,now));
  bad=release; bad.expiresMs=now; CHECK(!releaseAllowed(bad,c,state,now));
  bad=release; bad.kind=Kind::Pulse; CHECK(!releaseAllowed(bad,c,state,now));
  Packet manual=p;manual.kind=Kind::ManualPulse;
  state=s;state.armed=false;state.soilFresh=false;state.rawSoil=800;
  CHECK(pulseAllowed(manual,c,state,now)); // Delivery test bypasses soil trigger.
  config=c;config.calibrated=0;CHECK(pulseAllowed(manual,config,state,now));
  config=Config{};bad=manual;bad.pulseMs=0;CHECK(!pulseAllowed(bad,config,state,now));
  state.pulses=1;state.usedMs=200;state.lastPulseEnd=now;
  CHECK(pulseAllowed(manual,c,state,now)); // Manual requests bypass automatic soak.
  state.armed=true;CHECK(!pulseAllowed(manual,c,state,now));
  state.armed=false;state.pumping=true;CHECK(!pulseAllowed(manual,c,state,now));
  state.pumping=false;state.interrupted=true;CHECK(!pulseAllowed(manual,c,state,now));
  state.interrupted=false;state.waterPresent=false;CHECK(!pulseAllowed(manual,c,state,now));
  state.waterPresent=true;state.pulses=c.maxPulses;CHECK(!pulseAllowed(manual,c,state,now));
  state.pulses=1;state.usedMs=c.maxEpisodeMs;CHECK(!pulseAllowed(manual,c,state,now));
  state.usedMs=0;bad=manual;bad.pulseMs=c.pulseMs+1;CHECK(!pulseAllowed(bad,c,state,now));
  bad=manual;bad.pulseMs=0;CHECK(!pulseAllowed(bad,c,state,now));
  bad=manual;++bad.boot;CHECK(!pulseAllowed(bad,c,state,now));
  bad=manual;bad.expiresMs=now;CHECK(!pulseAllowed(bad,c,state,now));
  bad=manual;bad.sequence=state.sequence;CHECK(!pulseAllowed(bad,c,state,now));
  struct Journal {Config config;uint64_t sequence;uint32_t usedMs;uint16_t pulses;Result result;};
  const Journal spent{c,s.sequence,600,3,Result::Done};
  Packet reset=p;reset.kind=Kind::ConfigureNewEpisode;reset.config=c;
  ++reset.config.version;reset.configVersion=reset.config.version;
  state=s;state.armed=false;state.interrupted=true;state.waterPresent=false;state.soilFresh=false;
  auto journal=spent;
  CHECK(configureNewEpisode(reset,journal,state,now));
  CHECK(journal.config.version==reset.configVersion && journal.usedMs==0 && journal.pulses==0);
  CHECK(journal.result==Result::Applied && journal.sequence==reset.sequence);
  // A replay after subsequent spending cannot restore an allowance.
  journal.usedMs=200;journal.pulses=1;
  CHECK(!configureNewEpisode(reset,journal,state,now));
  bad=reset;++bad.sequence;CHECK(!configureNewEpisode(bad,journal,state,now));
  CHECK(journal.usedMs==200 && journal.pulses==1);
  journal=spent;state.pumping=true;CHECK(!configureNewEpisode(reset,journal,state,now));
  state.pumping=false;journal.result=Result::Running;CHECK(!configureNewEpisode(reset,journal,state,now));
  journal=spent;bad=reset;bad.kind=Kind::Config;CHECK(!configureNewEpisode(bad,journal,state,now));
  bad=reset;bad.sequence=journal.sequence;CHECK(!configureNewEpisode(bad,journal,state,now));
  bad=reset;++bad.boot;CHECK(!configureNewEpisode(bad,journal,state,now));
  bad=reset;bad.expiresMs=now;CHECK(!configureNewEpisode(bad,journal,state,now));
  bad=reset;bad.expiresMs=now+COMMAND_TTL_MS+1;CHECK(!configureNewEpisode(bad,journal,state,now));
  bad=reset;++bad.protocol;CHECK(!configureNewEpisode(bad,journal,state,now));
  bad=reset;bad.config.target=bad.config.low;CHECK(!configureNewEpisode(bad,journal,state,now));
  bad=reset;++bad.configVersion;CHECK(!configureNewEpisode(bad,journal,state,now));
  CHECK(journal.sequence==spent.sequence && journal.usedMs==600 && journal.pulses==3);
  Packet ack{};ack.boot=s.boot;ack.sequence=reset.sequence;ack.configVersion=reset.configVersion;
  ack.flags=StorageOk;ack.result=Result::Applied;
  CHECK(newEpisodeConfirmed(ack,s.boot,reset.sequence,reset.configVersion));
  bad=ack;bad.flags=0;CHECK(!newEpisodeConfirmed(bad,s.boot,reset.sequence,reset.configVersion));
  bad=ack;bad.flags|=PumpOn;CHECK(!newEpisodeConfirmed(bad,s.boot,reset.sequence,reset.configVersion));
  bad=ack;bad.flags|=NodeArmed;CHECK(!newEpisodeConfirmed(bad,s.boot,reset.sequence,reset.configVersion));
  bad=ack;bad.usedMs=1;CHECK(!newEpisodeConfirmed(bad,s.boot,reset.sequence,reset.configVersion));
  bad=ack;bad.pulses=1;CHECK(!newEpisodeConfirmed(bad,s.boot,reset.sequence,reset.configVersion));
  bad=ack;--bad.sequence;CHECK(!newEpisodeConfirmed(bad,s.boot,reset.sequence,reset.configVersion));
  bad=ack;++bad.boot;CHECK(!newEpisodeConfirmed(bad,s.boot,reset.sequence,reset.configVersion));
  bad=ack;--bad.configVersion;CHECK(!newEpisodeConfirmed(bad,s.boot,reset.sequence,reset.configVersion));
  bad=ack;--bad.sequence;CHECK(staleStatus(bad,ack)); // Same millisecond, old budget.
  bad=ack;CHECK(!staleStatus(bad,ack)); // Duplicate acknowledgement.
  bad=ack;++bad.boot;CHECK(!staleStatus(bad,ack)); // New boot is reconciled separately.
  std::printf("PASS: %d node admission checks\n",checks);
}
