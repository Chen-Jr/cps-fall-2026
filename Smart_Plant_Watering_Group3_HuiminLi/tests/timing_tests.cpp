#include "PlantTiming.h"
#include <cstdio>
#include <cstdlib>
#include <limits>
using namespace plant;
int main() {
  int checks=0;
#define CHECK(x) do{++checks;if(!(x)){std::fprintf(stderr,"FAIL %d: %s\n",__LINE__,#x);return 1;}}while(0)
  TimingMetric s;
  CHECK(s.count==0);
  s.record(10,1600);s.record(20,3200);s.record(5,800);
  CHECK(s.count==3);CHECK(s.minUs==5);CHECK(s.maxUs==20);CHECK(s.totalUs==35);
  CHECK(s.minCycles==800);CHECK(s.maxCycles==3200);CHECK(s.totalCycles==5600);
  CHECK(cycleDelta(10,UINT32_MAX-9)==20);
  CHECK(cycleDelta(3200,1600)==1600);
  s.count=UINT32_MAX;s.record(999,999);CHECK(s.count==UINT32_MAX);CHECK(s.maxUs==20);
  std::printf("PASS %d timing checks\n",checks);
}
