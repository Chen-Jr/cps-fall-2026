#pragma once
#include <stddef.h>
#include <stdint.h>
#include <cmath>
#include <limits>

namespace plant {
// Equal coefficients h[k]=1/N. Output stays unavailable until N accepted samples.
// Callers reject sensor-specific failure sentinels before calling push().
template<size_t N> class Fir {
  static_assert(N>0 && N<=UINT32_MAX,"FIR requires at least one tap");
  float samples_[N]{};
  size_t next_=0, count_=0;
  uint32_t periodMs_, lastAt_=0;
  bool haveSample_=false;
  float output_=std::numeric_limits<float>::quiet_NaN();
  bool validPeriod() const {return periodMs_>0 && periodMs_<=UINT32_MAX/3;}
  uint32_t maximumGap() const {return periodMs_+periodMs_/2;}
 public:
  explicit Fir(uint32_t periodMs):periodMs_(periodMs){}
  void reset(){
    next_=count_=0;lastAt_=0;haveSample_=false;
    output_=std::numeric_limits<float>::quiet_NaN();
  }
  bool push(float x,uint32_t now){
    // An invalid sample interrupts continuity even if it arrives early.
    if(!validPeriod() || !std::isfinite(x)){reset();return false;}
    if(haveSample_){
      const uint32_t gap=uint32_t(now-lastAt_);
      // Signed half-range ordering supports rollover and rejects older timestamps.
      if(gap>=0x80000000UL || gap<periodMs_)return false;
      // A gap over 150% of the nominal period starts a fresh warmup.
      if(gap>maximumGap())reset();
    }
    samples_[next_]=x;next_=(next_+1)%N;
    if(count_<N)++count_;
    lastAt_=now;haveSample_=true;
    if(count_==N){
      float sum=0;
      for(size_t i=0;i<N;++i)sum+=samples_[i];
      if(!std::isfinite(sum)){reset();return false;}
      output_=sum*(1.0f/float(N));
      if(!std::isfinite(output_)){reset();return false;}
    }
    return true;
  }
  bool ready(uint32_t now) const {
    return validPeriod() && haveSample_ && count_==N && uint32_t(now-lastAt_)<=maximumGap();
  }
  float value(uint32_t now) const {
    return ready(now)?output_:std::numeric_limits<float>::quiet_NaN();
  }
  uint32_t count() const {return static_cast<uint32_t>(count_);}
};
}
