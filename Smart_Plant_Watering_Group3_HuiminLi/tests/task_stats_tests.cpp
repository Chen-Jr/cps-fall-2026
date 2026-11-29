#include "PlantTaskAccounting.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
using namespace plant;
static int checks=0;
#define CHECK(x) do {++checks;if(!(x)){std::fprintf(stderr,"FAIL %d %s\n",__LINE__,#x);std::exit(1);}}while(0)
bool near(float a,float b) {return std::fabs(a-b)<0.001f;}
TaskCounterSnapshot snapshot(uint32_t ms,uint32_t total,uint32_t idle,uint32_t app) {
  TaskCounterSnapshot s{};s.wallMs=ms;s.total=total;s.count=2;
  s.tasks[0]={1,idle,true};s.tasks[1]={2,app,false};return s;
}
int main() {
  auto a=snapshot(1000,1000000,800000,200000);
  auto b=snapshot(2000,2000000,1550000,450000);
  auto r=accountTasks(a,b);
  CHECK(r.valid);CHECK(r.intervalMs==1000);CHECK(near(r.busyPct,25));
  CHECK(near(r.taskPct[0],75));CHECK(near(r.taskPct[1],25));
  CHECK(!accountTasks(a,snapshot(1500,1500000,1000000,500000)).valid);
  auto late=b;late.wallMs=601001;CHECK(!accountTasks(a,late).valid);
  late.wallMs=601000;CHECK(accountTasks(a,late).valid);
  auto zero=b;zero.total=a.total;CHECK(!accountTasks(a,zero).valid);
  auto wrong=b;wrong.tasks[0].runtime=a.tasks[0].runtime+1000001;CHECK(!accountTasks(a,wrong).valid);
  auto missing=b;missing.tasks[0].idle=false;CHECK(!accountTasks(a,missing).valid);
  missing=b;missing.tasks[0].id=9;CHECK(!accountTasks(a,missing).valid);
  auto fresh=b;fresh.tasks[1].id=3;r=accountTasks(a,fresh);
  CHECK(r.valid);CHECK(std::isnan(r.taskPct[1]));CHECK(near(r.busyPct,25));
  // Task numbers are identities. A new task must not inherit an old task percentage.
  auto overflow=b;overflow.count=TASK_LIMIT+1;CHECK(!accountTasks(a,overflow).valid);
  overflow=a;overflow.count=TASK_LIMIT+1;CHECK(!accountTasks(overflow,b).valid);
  auto noTasks=b;noTasks.count=0;CHECK(!accountTasks(a,noTasks).valid);
  auto other=b;other.tasks[1].runtime=a.tasks[1].runtime+1000001;
  r=accountTasks(a,other);CHECK(r.valid);CHECK(std::isnan(r.taskPct[1]));
  // Wrap total and per-task counters independently with unsigned subtraction.
  auto wa=snapshot(1000,UINT32_MAX-499999,UINT32_MAX-399999,UINT32_MAX-99999);
  auto wb=snapshot(2000,500000,350000,150000);r=accountTasks(wa,wb);
  CHECK(r.valid);CHECK(near(r.busyPct,25));CHECK(near(r.taskPct[1],25));
  wa=a;wb=b;wa.wallMs=UINT32_MAX-499;wb.wallMs=500;
  r=accountTasks(wa,wb);CHECK(r.valid);CHECK(r.intervalMs==1000);
  auto idleAll=b;idleAll.tasks[0].runtime=a.tasks[0].runtime+1000000;
  r=accountTasks(a,idleAll);CHECK(r.valid);CHECK(near(r.busyPct,0));
  auto busyAll=b;busyAll.tasks[0].runtime=a.tasks[0].runtime;
  r=accountTasks(a,busyAll);CHECK(r.valid);CHECK(near(r.busyPct,100));
  // Each core can independently accumulate a full interval of idle time.
  auto multiA=a,multiB=b;multiA.count=multiB.count=3;
  multiA.tasks[2]={3,900000,true};multiB.tasks[2]={3,1850000,true};
  multiB.tasks[1].runtime=multiA.tasks[1].runtime+300000;
  r=accountTasks(multiA,multiB,2);CHECK(r.valid);CHECK(near(r.busyPct,15));
  CHECK(near(r.taskPct[0],37.5f));CHECK(near(r.taskPct[2],47.5f));CHECK(near(r.taskPct[1],15));
  CHECK(!accountTasks(multiA,multiB).valid); // Two idle tasks cannot describe one core.
  CHECK(!accountTasks(a,b,2).valid); // Missing one core's idle task.
  CHECK(!accountTasks(a,b,0).valid);
  multiB.tasks[0].runtime=multiA.tasks[0].runtime;
  multiB.tasks[2].runtime=multiA.tasks[2].runtime+1000000;
  r=accountTasks(multiA,multiB,2);CHECK(r.valid);CHECK(near(r.busyPct,50));
  multiB.tasks[0].runtime=multiA.tasks[0].runtime+1000000;
  r=accountTasks(multiA,multiB,2);CHECK(r.valid);CHECK(near(r.busyPct,0));
  multiB.tasks[2].runtime=multiA.tasks[2].runtime+1000001;
  CHECK(!accountTasks(multiA,multiB,2).valid);
  multiB.tasks[0].runtime=multiA.tasks[0].runtime;
  multiB.tasks[2].runtime=multiA.tasks[2].runtime;
  r=accountTasks(multiA,multiB,2);CHECK(r.valid);CHECK(near(r.busyPct,100));
  // Normalize after unsigned subtraction, including runtime counter wrap.
  auto dualWrapA=multiA,dualWrapB=multiB;
  dualWrapA.total=UINT32_MAX-499999;dualWrapB.total=500000;
  dualWrapB.tasks[0].runtime=dualWrapA.tasks[0].runtime+900000;
  dualWrapB.tasks[2].runtime=dualWrapA.tasks[2].runtime+950000;
  r=accountTasks(dualWrapA,dualWrapB,2);CHECK(r.valid);CHECK(near(r.busyPct,7.5f));
  std::printf("PASS %d task accounting checks\n",checks);
}
