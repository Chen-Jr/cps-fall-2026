#pragma once
#include "Arduino.h"
class Preferences { std::string ns; public:
  static std::map<std::string,double>& store(){ static std::map<std::string,double> m; return m; }
  bool begin(const char* n,bool){ns=n;return true;} void end(){}
  bool has(const char* k){return store().count(ns+"/"+k)>0;}
  float getFloat(const char* k,float d){return has(k)?(float)store()[ns+"/"+k]:d;} int getInt(const char* k,int d){return has(k)?(int)store()[ns+"/"+k]:d;}
  bool getBool(const char* k,bool d){return has(k)?store()[ns+"/"+k]!=0:d;}
  void putFloat(const char* k,float v){store()[ns+"/"+k]=v;} void putInt(const char* k,int v){store()[ns+"/"+k]=v;} void putBool(const char* k,bool v){store()[ns+"/"+k]=v;}
};
