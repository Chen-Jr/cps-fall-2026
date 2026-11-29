#pragma once
#include <stdint.h>

namespace plant {
// Channel acquisition for the Canada/US 2.4 GHz channel set. Timing is wrap-safe.
class RadioRecovery {
  uint32_t lastHop_ = 0;
  uint8_t channel_ = 1;
public:
  void begin(uint32_t now, uint8_t channel) { lastHop_=now;channel_=channel; }
  bool overdue(uint32_t now,uint32_t lastDelivery) const {
    return uint32_t(now-lastDelivery)>=8000;
  }
  uint8_t next(uint32_t now,uint32_t lastDelivery,bool allowed) {
    if(!allowed || !overdue(now,lastDelivery) || uint32_t(now-lastHop_)<1000)return 0;
    lastHop_=now;
    channel_=channel_>=11?1:uint8_t(channel_+1);
    return channel_;
  }
};
}
