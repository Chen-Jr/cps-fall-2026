#include "PlantRadioRecovery.h"
#include <cassert>
#include <cstdio>

int main() {
  plant::RadioRecovery radio;
  radio.begin(0,1);
  assert(!radio.overdue(7999,0));
  assert(radio.next(7999,0,true)==0);
  assert(radio.next(8000,0,false)==0); // Pump active: never hop.
  assert(radio.next(8000,0,true)==2);
  assert(radio.next(8999,0,true)==0);
  assert(radio.next(9000,0,true)==3);
  assert(radio.next(10000,9500,true)==0); // Successful peer delivery locks channel.
  assert(!radio.overdue(17000,9500));
  assert(radio.next(17500,9500,true)==4);
  for(uint32_t now=18500;now<=25500;now+=1000)radio.next(now,9500,true);
  assert(radio.next(26500,9500,true)==2); // Includes wrap from channel 11 to 1.
  radio.begin(UINT32_MAX-4000,6);
  assert(radio.next(3998,UINT32_MAX-4000,true)==0);
  assert(radio.next(3999,UINT32_MAX-4000,true)==7);
  assert(radio.next(4999,4500,true)==0);
  std::puts("PASS: 8 s recovery delay, 1 s dwell, pump inhibit, delivery lock, channel and clock wrap");
}
