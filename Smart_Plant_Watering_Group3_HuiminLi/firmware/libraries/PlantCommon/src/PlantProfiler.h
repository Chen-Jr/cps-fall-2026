#pragma once
#include <Arduino.h>
#include <esp_cpu.h>
#include <esp_timer.h>
#include "PlantTiming.h"
namespace plant {
enum Stage { SensorRead, FirProcess, RadioReceive, RadioSend, Feedback, HttpService, LoopWork, ProfileOverhead, StageCount };
inline const char* stageName(size_t stage){
  const char* names[]={"sensor_read","fir","radio_receive","radio_send","control","http","loop","profile_overhead"};
  return stage<StageCount?names[stage]:"invalid";
}
struct Profiler { TimingMetric stage[StageCount]; };
// Observed elapsed cycles include other tasks/interrupts running within this interval.
class ProfileScope {
  TimingMetric& metric;
  int64_t startedUs;
  uint32_t startedCycles;
 public:
  ProfileScope(Profiler& p,Stage s):metric(p.stage[s]),startedUs(esp_timer_get_time()),startedCycles(esp_cpu_get_cycle_count()){}
  ~ProfileScope(){
    const uint32_t endCycles=esp_cpu_get_cycle_count();
    const int64_t us=esp_timer_get_time()-startedUs;
    // 32-bit cycle subtraction is valid only before one wrap at the active clock.
    if(us>=0 && us<20000000)metric.record(uint32_t(us),cycleDelta(endCycles,startedCycles));
  }
};
inline void printProfile(Stream& output,const Profiler& p){
  output.println("Observed block timing; includes waits/preemption; maxima are not proven WCET.");
  for(size_t i=0;i<StageCount;++i){
    const TimingMetric& s=p.stage[i];
    output.printf("%s count=%lu min_us=%lu max_us=%lu max_cycles=%lu\n",stageName(i),(unsigned long)s.count,
      (unsigned long)(s.count?s.minUs:0),(unsigned long)s.maxUs,(unsigned long)s.maxCycles);
  }
}
}
