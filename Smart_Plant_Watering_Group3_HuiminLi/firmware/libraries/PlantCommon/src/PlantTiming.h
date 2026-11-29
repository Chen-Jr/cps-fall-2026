#pragma once
#include <stdint.h>
#include <limits>
namespace plant {
inline uint32_t cycleDelta(uint32_t end,uint32_t start){return uint32_t(end-start);}
struct TimingMetric {
  uint32_t count=0,minUs=UINT32_MAX,maxUs=0,minCycles=UINT32_MAX,maxCycles=0;
  uint64_t totalUs=0,totalCycles=0;
  void record(uint32_t us,uint32_t cycles){
    if(count==UINT32_MAX)return;
    ++count;totalUs+=us;totalCycles+=cycles;
    if(us<minUs)minUs=us;if(us>maxUs)maxUs=us;
    if(cycles<minCycles)minCycles=cycles;if(cycles>maxCycles)maxCycles=cycles;
  }
};
}
