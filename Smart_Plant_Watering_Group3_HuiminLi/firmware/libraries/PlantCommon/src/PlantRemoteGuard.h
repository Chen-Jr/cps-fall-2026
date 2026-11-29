#pragma once
#include <stdint.h>
#include <string.h>

namespace plant {
// At most 20 accepted requests can fit in the 10 s validity window. Keeping
// 32 IDs therefore prevents a QoS retransmission from repeating an action.
class RemoteGuard {
  struct Seen { char id[65]{}; } seen_[32];
  uint8_t next_ = 0;
  uint32_t last_ = 0;
  bool accepted_ = false;
public:
  enum Result { Accept, InvalidId, Expired, Duplicate, TooFast };
  Result admit(const char* id, uint32_t expires, uint32_t received, uint32_t now, bool stop=false) {
    const size_t length = id ? strlen(id) : 0;
    if (!length || length > 64) return InvalidId;
    for (size_t i=0;i<length;++i) {
      const char c=id[i];
      if (!((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='-'||c=='_')) return InvalidId;
    }
    if (int32_t(expires-now)<=0 || uint32_t(expires-now)>10000 || uint32_t(now-received)>5000) return Expired;
    // STOP is idempotent and must remain available immediately after a dose.
    // It does not evict replay protection for commands that can run the pump.
    if (stop) return Accept;
    for (const auto& seen:seen_) if (!strcmp(seen.id,id)) return Duplicate;
    if (accepted_ && uint32_t(now-last_)<500) return TooFast;
    strcpy(seen_[next_].id,id);next_=(next_+1)%32;
    last_=now;accepted_=true;
    return Accept;
  }
};
}
