#include "PlantControl.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
using namespace plant;
static int checks = 0;
#define CHECK(x) do { ++checks; if (!(x)) { std::fprintf(stderr,"FAIL line %d: %s\n",__LINE__,#x); std::exit(1); } } while (0)
static Config calibrated() {
  Config c; c.calibrated = 2; c.low=2700; c.target=2550; c.noise=20;
  c.pulseMs = 200; c.minPulseMs = 100; c.maxPulseMs = 300;
  c.observationMs = c.soakMs = c.extraWaitMs = 1000;
  c.maxEpisodeMs = 600; c.maxPulses = 3;
  c.conservativePulseMs = 100; c.conservativeSoakMs = 2000;
  return c;
}
static Decision read(Controller& x,const Config& c,float m,uint32_t now,uint32_t id,
                     uint32_t used=0,uint16_t pulses=0,float t=22,float rh=50,bool fresh=true) {
  return x.evaluate(c,m,t,rh,fresh,now,id,used,pulses);
}
int main() {
  Config c = calibrated();
  CHECK(validateConfig(c)); CHECK(validateConfig(c,true));
  CHECK(validateConfig(Config{})); CHECK(!validateConfig(Config{},true));
  CHECK(moisture(1854,c)==1854);
  CHECK(moisture(1854,Config{})==1854); // No reference endpoints required.
  CHECK(moisture(1850.5f,c)==1850.5f); // FIR fractions remain visible.
  CHECK(std::isnan(moisture(65535,c)));
  CHECK(std::isnan(moisture(0,c)) && std::isnan(moisture(4095,c)));
  CHECK(moisture(100,c)==100); CHECK(moisture(3000,c)==3000);
  Config bad=c; bad.low=bad.target; CHECK(!validateConfig(bad));
  bad=c; bad.noise=std::numeric_limits<float>::quiet_NaN(); CHECK(!validateConfig(bad));
  bad=c; bad.minPulseMs=301; CHECK(!validateConfig(bad));
  bad=c; bad.maxPulseMs=HARD_MAX_PULSE_MS+1; CHECK(!validateConfig(bad));
  bad=c; bad.observationMs=0; CHECK(!validateConfig(bad));
  bad=c; bad.maxAgeMs=COMMAND_TTL_MS+1; CHECK(!validateConfig(bad));
  bad=c; bad.maxEpisodeMs=199; CHECK(!validateConfig(bad));
  bad=c; std::memset(bad.name,'x',sizeof(bad.name)); CHECK(!validateConfig(bad));
  Controller x;
  CHECK(x.arm(c,0));
  CHECK(read(x,c,2800,0,1).action==Action::None);
  CHECK(read(x,c,2800,1000,1).action==Action::None); // A duplicate is not a second observation.
  CHECK(read(x,c,2800,999,2).action==Action::None);
  Decision d=read(x,c,2800,1000,3); CHECK(d.action==Action::Pulse); CHECK(d.pulseMs==200);
  x.dispatched(2800,1000,1000);
  CHECK(read(x,c,2800,10000,4,200,1).action==Action::None); // Still awaiting actuator outcome.
  x.completed(1100);
  CHECK(read(x,c,2750,2099,5,200,1).action==Action::None);
  CHECK(read(x,c,2750,2100,6,200,1).action==Action::Pulse);
  x.dispatched(2560,2100,1000); x.completed(2200);
  CHECK(read(x,c,2550,3200,7,400,2).action==Action::Release); // Target wins over response noise.
  CHECK(x.phase()==Phase::Idle);
  CHECK(read(x,c,2800,4200,8).action==Action::None);
  CHECK(read(x,c,2800,5200,9).action==Action::Pulse);

  Controller settling; CHECK(settling.arm(c,0)); read(settling,c,2800,0,1);
  read(settling,c,2800,1000,2); settling.dispatched(2800,1000,1000); settling.completed(1100);
  CHECK(read(settling,c,2540,1101,3,600,3).action==Action::None);
  CHECK(settling.phase()==Phase::Waiting); // A transient wet reading cannot release the episode early.
  CHECK(read(settling,c,2540,2100,4,600,3).action==Action::Release);

  Controller capSoak; CHECK(capSoak.arm(c,0)); read(capSoak,c,2800,0,1);
  read(capSoak,c,2800,1000,2); capSoak.dispatched(2800,1000,1000); capSoak.completed(1100);
  CHECK(read(capSoak,c,2800,1101,3,600,3).action==Action::None);
  CHECK(capSoak.phase()==Phase::Waiting);
  CHECK(read(capSoak,c,2800,2100,4,600,3).action==Action::None);
  CHECK(capSoak.phase()==Phase::Fault);

  Controller no; CHECK(no.arm(c,0)); read(no,c,2800,0,1); read(no,c,2800,1000,2);
  no.dispatched(2800,1000,1000); no.completed(1100);
  CHECK(read(no,c,2800,2100,3,200,1).action==Action::None); CHECK(no.phase()==Phase::Extended);
  CHECK(read(no,c,2800,3099,4,200,1).action==Action::None);
  no.disarm(); CHECK(no.arm(c,3100)); // Rearming retains the bounded extension.
  CHECK(read(no,c,2800,3100,5,200,1).action==Action::None); CHECK(no.phase()==Phase::Fault);
  CHECK(!no.isArmed()); CHECK(!no.arm(c,3200));
  CHECK(read(no,c,2540,4100,6,200,1).action==Action::Release);

  Controller stale; CHECK(stale.arm(c,0)); read(stale,c,2800,0,1);
  CHECK(read(stale,c,2800,1000,2,0,0,22,50,false).action==Action::None);
  CHECK(read(stale,c,2800,2000,3).action==Action::None); // Invalid data resets consecutive lows.
  CHECK(read(stale,c,2800,3000,4).action==Action::Pulse);

  Controller cold; CHECK(cold.arm(c,0)); read(cold,c,2800,0,1,0,0,10,90);
  CHECK(read(cold,c,2800,1000,2,0,0,10,90).pulseMs==100);
  Config tiny=c; tiny.conservativePulseMs=50;
  Controller floor; CHECK(floor.arm(tiny,0)); read(floor,tiny,2800,0,1,0,0,10,90);
  CHECK(read(floor,tiny,2800,1000,2,0,0,10,90).action==Action::None);

  Controller cap; CHECK(cap.arm(c,0)); read(cap,c,2800,0,1,600,3);
  CHECK(cap.phase()==Phase::Fault); CHECK(!cap.arm(c,1000));
  CHECK(read(cap,c,2500,2000,2,600,3).action==Action::Release);
  Controller remaining; CHECK(remaining.arm(c,0)); read(remaining,c,2800,0,1,550,2);
  CHECK(read(remaining,c,2800,1000,2,550,2).action==Action::None);

  Controller reboot; reboot.restore(200,1,false); CHECK(reboot.phase()==Phase::Unknown);
  CHECK(!reboot.arm(c,0)); CHECK(read(reboot,c,2800,1000,1,200,1).action==Action::None);
  CHECK(read(reboot,c,2500,2000,2,200,1).action==Action::Release);
  CHECK(reboot.arm(c,3000));
  Controller unknown; CHECK(unknown.arm(c,0)); unknown.unknown("Missing result");
  CHECK(!unknown.arm(c,1)); CHECK(read(unknown,c,2800,1000,1).action==Action::None);

  Controller wrap; uint32_t start=UINT32_MAX-499; CHECK(wrap.arm(c,start));
  CHECK(read(wrap,c,2800,start,1).action==Action::None);
  CHECK(read(wrap,c,2800,500,2).action==Action::Pulse);
  CHECK(elapsed(500,start,1000)); CHECK(future(1000,500)); CHECK(!future(500,1000));
  Controller edge; CHECK(edge.arm(c,0));
  CHECK(read(edge,c,2700,0,1).action==Action::None);
  CHECK(read(edge,c,2700,1000,2).action==Action::None); // Equality does not start watering.
  CHECK(read(edge,c,2701,2000,3).action==Action::None);
  CHECK(read(edge,c,2701,3000,4).action==Action::Pulse);
  edge.dispatched(2800,3000,1000);edge.completed(3100);
  CHECK(read(edge,c,2810,4100,5,200,1).action==Action::None);
  CHECK(edge.phase()==Phase::Extended); // ADC increase is not a wetting response.
  Config legacy=c;legacy.calibrated=1;legacy.low=30;legacy.target=45;legacy.noise=2;
  const uint32_t oldVersion=legacy.version;
  CHECK(migrateLegacySoilConfig(legacy));
  CHECK(legacy.calibrated==0 && legacy.low==0 && legacy.target==0 && legacy.noise==8);
  CHECK(legacy.version==oldVersion+1 && legacy.pulseMs==c.pulseMs && legacy.maxEpisodeMs==c.maxEpisodeMs);
  CHECK(validateConfig(legacy) && !validateConfig(legacy,true));
  CHECK(!migrateLegacySoilConfig(legacy) && legacy.version==oldVersion+1);
  Config legacyUnset=c;legacyUnset.calibrated=0;legacyUnset.low=30;legacyUnset.target=45;
  CHECK(migrateLegacySoilConfig(legacyUnset));
  legacyUnset=legacy;legacyUnset.calibrated=1;legacyUnset.version=UINT32_MAX;
  CHECK(!migrateLegacySoilConfig(legacyUnset) && !validateConfig(legacyUnset));
  CHECK(!migrateLegacySoilConfig(c));
  std::printf("PASS %d control checks\n",checks);
}
