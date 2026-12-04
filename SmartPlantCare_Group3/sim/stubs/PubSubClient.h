#pragma once
#include "Arduino.h"
#include "WiFi.h"
#include <functional>
class PubSubClient { public:
  typedef void (*CB)(char*,uint8_t*,unsigned int); CB cb=nullptr;
  PubSubClient(WiFiClient&){}
  void setServer(const char*,int){} void setBufferSize(int){} void setCallback(CB c){cb=c;}
  bool connect(const char*); bool connect(const char* a,const char*,const char*){return connect(a);}
  bool publish(const char* t,const char* p,bool retain=false); bool publish(const char* t,const uint8_t* p,unsigned n,bool r){return true;}
  bool subscribe(const char* t); bool loop(); void disconnect(){}
};
