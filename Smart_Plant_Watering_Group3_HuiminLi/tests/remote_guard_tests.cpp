#include "PlantRemoteGuard.h"
#include <cassert>
#include <cstdio>
int main() {
  using G=plant::RemoteGuard;
  G guard;
  assert(guard.admit("a",11000,1000,1000)==G::Accept);
  assert(guard.admit("a",11000,1500,1500)==G::Duplicate);
  assert(guard.admit("b",11000,1100,1100)==G::TooFast);
  assert(guard.admit("stop",11000,1100,1100,true)==G::Accept);
  assert(guard.admit("stop",1100,1100,1100,true)==G::Expired);
  assert(guard.admit("b",11000,1500,1500)==G::Accept);
  assert(guard.admit("bad/id",12000,2000,2000)==G::InvalidId);
  assert(guard.admit("c",2000,2000,2000)==G::Expired);
  assert(guard.admit("c",12001,2000,2000)==G::Expired);
  assert(guard.admit("c",12000,0,6000)==G::Expired);
  G wrap;
  assert(wrap.admit("wrapped",3000,UINT32_MAX-999,UINT32_MAX-999)==G::Accept);
  // Even with maximum accepted traffic, a request cannot leave the replay
  // ring before its deadline. Invalid/rate-limited requests do not evict IDs.
  G replay;
  assert(replay.admit("first",10001,1,1)==G::Accept);
  for (unsigned n=1;n<=19;++n) {
    char id[12];std::snprintf(id,sizeof(id),"id%u",n);
    assert(replay.admit(id,10001,n*500+1,n*500+1)==G::Accept);
  }
  assert(replay.admit("first",10001,9999,9999)==G::Duplicate);
  std::puts("PASS remote request expiry, queue age, replay, rate limit and uptime wrap");
}
