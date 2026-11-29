#pragma once
#include <Preferences.h>
#include <stdint.h>
#include <type_traits>
#include <cstring>
namespace plant {
inline uint32_t recordCrc(const uint8_t* p, size_t n) {
  uint32_t crc = 0xffffffff;
  while (n--) { crc ^= *p++; for (int b=0;b<8;++b) crc=(crc>>1)^((0u-(crc&1))&0xedb88320); }
  return ~crc;
}
template<class T> class Store {
  static_assert(std::is_trivially_copyable<T>::value, "Persistent record must be a value type");
  struct Record { uint32_t schema, length, crc; T value; };
  Preferences prefs;
  bool ready = false;
public:
  bool begin(const char* name) { ready=prefs.begin(name,false); return ready; }
  bool exists() { return ready && prefs.isKey("record"); }
  bool load(T& value) {
    Record r{};
    if (!ready || prefs.getBytesLength("record")!=sizeof(r) || prefs.getBytes("record",&r,sizeof(r))!=sizeof(r)) return false;
    if(r.schema!=1 || r.length!=sizeof(T) || r.crc!=recordCrc(reinterpret_cast<const uint8_t*>(&r.value),sizeof(T))) return false;
    value=r.value; return true;
  }
  bool save(const T& value) {
    Record r{}; r.schema=1;r.length=sizeof(T);r.value=value;
    r.crc=recordCrc(reinterpret_cast<const uint8_t*>(&r.value),sizeof(T));
    if(!ready || prefs.putBytes("record",&r,sizeof(r))!=sizeof(r)) return false;
    Record check{};
    return prefs.getBytes("record",&check,sizeof(check))==sizeof(check) && memcmp(&r,&check,sizeof(r))==0;
  }
};
}
