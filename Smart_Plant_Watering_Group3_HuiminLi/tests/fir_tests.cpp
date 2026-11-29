#include "PlantFir.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
using namespace plant;
static int checks=0;
#define CHECK(x) do {++checks;if(!(x)){std::fprintf(stderr,"FAIL line %d: %s\n",__LINE__,#x);std::exit(1);}}while(0)
static bool near(float a,float b,float tolerance=0.00001f){return std::fabs(a-b)<=tolerance;}

int main(){
  Fir<8> constant(2000);
  CHECK(constant.count()==0);CHECK(!constant.ready(0));CHECK(std::isnan(constant.value(0)));
  for(uint32_t i=0;i<8;++i){
    CHECK(constant.push(500.0f,i*2000));CHECK(constant.count()==i+1);
    CHECK(constant.ready(i*2000)==(i==7));
  }
  CHECK(near(constant.value(14000),500));CHECK(constant.count()==8);
  CHECK(constant.ready(17000));CHECK(!constant.ready(17001));
  CHECK(std::isnan(constant.value(17001)));
  CHECK(!constant.push(800,15000));CHECK(constant.count()==8);
  CHECK(near(constant.value(15000),500));
  CHECK(!constant.push(800,14000));CHECK(constant.count()==8);
  CHECK(!constant.push(800,13000));CHECK(constant.count()==8);
  CHECK(constant.push(500,16000));CHECK(near(constant.value(16000),500));

  Fir<8> step(2000);
  for(uint32_t i=0;i<8;++i)CHECK(step.push(0,i*2000));
  for(uint32_t i=0;i<8;++i){CHECK(step.push(8,(i+8)*2000));CHECK(near(step.value((i+8)*2000),float(i+1)));}
  CHECK(near(step.value(30000),8));

  Fir<8> impulse(2000);
  for(uint32_t i=0;i<8;++i)CHECK(impulse.push(0,i*2000));
  float h[8]{};float weight=0,moment=0;
  for(uint32_t i=0;i<8;++i){
    CHECK(impulse.push(i==0?1.0f:0.0f,(i+8)*2000));
    h[i]=impulse.value((i+8)*2000);CHECK(near(h[i],0.125f));
    weight+=h[i];moment+=float(i)*h[i];
  }
  CHECK(near(weight,1));CHECK(near(moment/weight*2.0f,7));
  for(uint32_t i=0;i<8;++i)CHECK(near(h[i],h[7-i]));
  CHECK(impulse.push(0,32000));CHECK(near(impulse.value(32000),0));

  Fir<8> rejection(2000);
  const float pi=3.14159265358979323846f;
  for(uint32_t i=0;i<32;++i){
    CHECK(rejection.push(std::sin(2*pi*float(i)/8),i*2000));
    if(i>=7)CHECK(near(rejection.value(i*2000),0));
  }

  Fir<8> invalid(2000);
  CHECK(invalid.push(2,0));
  CHECK(!invalid.push(std::numeric_limits<float>::quiet_NaN(),1));CHECK(invalid.count()==0);
  CHECK(!invalid.push(std::numeric_limits<float>::infinity(),2000));CHECK(!invalid.ready(2000));
  CHECK(!invalid.push(-std::numeric_limits<float>::infinity(),4000));
  for(uint32_t i=0;i<8;++i)CHECK(invalid.push(-10,i*2000));
  CHECK(near(invalid.value(14000),-10));
  CHECK(invalid.push(4,18000));CHECK(invalid.count()==1);CHECK(!invalid.ready(18000));
  for(uint32_t i=1;i<8;++i)CHECK(invalid.push(4,18000+i*2000));
  CHECK(near(invalid.value(32000),4));
  invalid.reset();CHECK(invalid.count()==0);CHECK(!invalid.ready(32000));

  Fir<8> jitter(2000);
  CHECK(jitter.push(1,0));CHECK(jitter.push(1,3000));CHECK(jitter.count()==2);
  CHECK(jitter.push(1,6001));CHECK(jitter.count()==1);
  CHECK(jitter.push(1,100000));CHECK(jitter.count()==1);
  CHECK(!jitter.push(1,99999));CHECK(jitter.count()==1);

  Fir<8> wrapped(2000);
  const uint32_t start=UINT32_MAX-999;
  for(uint32_t i=0;i<8;++i)CHECK(wrapped.push(12,start+i*2000));
  CHECK(wrapped.ready(start+14000));CHECK(near(wrapped.value(start+14000),12));
  CHECK(wrapped.ready(start+17000));CHECK(!wrapped.ready(start+17001));

  Fir<8> overflow(2000);
  for(uint32_t i=0;i<7;++i)CHECK(overflow.push(std::numeric_limits<float>::max(),i*2000));
  CHECK(!overflow.push(std::numeric_limits<float>::max(),14000));CHECK(overflow.count()==0);
  CHECK(std::isnan(overflow.value(14000)));
  Fir<8> zeroPeriod(0);CHECK(!zeroPeriod.push(1,0));CHECK(!zeroPeriod.ready(0));
  std::printf("PASS %d FIR checks\n",checks);
}
