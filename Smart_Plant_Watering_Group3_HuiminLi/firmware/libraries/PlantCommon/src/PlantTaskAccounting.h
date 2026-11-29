#pragma once
#include <stdint.h>
#include <stddef.h>
#include <cmath>

namespace plant {
constexpr size_t TASK_LIMIT=24;
struct TaskCounter {
  uint32_t id=0,runtime=0;
  bool idle=false;
};
struct TaskCounterSnapshot {
  uint32_t wallMs=0,total=0;
  size_t count=0;
  TaskCounter tasks[TASK_LIMIT]{};
};
struct TaskAccountingResult {
  bool valid=false;
  uint32_t intervalMs=0;
  float busyPct=NAN;
  float taskPct[TASK_LIMIT];
  const char* error="Two valid snapshots required";
  TaskAccountingResult() {for(size_t i=0;i<TASK_LIMIT;++i)taskPct[i]=NAN;}
};

// Match task creation numbers, rather than handles that can be reused after deletion.
inline TaskAccountingResult accountTasks(const TaskCounterSnapshot& previous,
                                         const TaskCounterSnapshot& current,size_t coreCount=1) {
  TaskAccountingResult r;
  r.intervalMs=uint32_t(current.wallMs-previous.wallMs);
  if(!previous.count || !current.count || previous.count>TASK_LIMIT || current.count>TASK_LIMIT) {
    r.error="Task snapshot unavailable or exceeds capacity";return r;
  }
  if(r.intervalMs<1000 || r.intervalMs>600000) {
    r.error="Capture interval must be 1 to 600 seconds";return r;
  }
  if(!coreCount || coreCount>TASK_LIMIT) {r.error="Invalid CPU core count";return r;}
  const uint32_t total=uint32_t(current.total-previous.total);
  if(!total) {r.error="Runtime counter did not advance";return r;}
  // ESP-IDF returns one elapsed runtime counter, while tasks on each core
  // independently accumulate runtime. Percentages use total chip capacity.
  const uint64_t capacity=uint64_t(total)*coreCount;
  uint64_t idle=0;
  size_t idleCount=0;
  for(size_t i=0;i<current.count;++i) {
    const TaskCounter& c=current.tasks[i];
    const TaskCounter* old=nullptr;
    for(size_t j=0;j<previous.count;++j) {
      if(c.id==previous.tasks[j].id) {old=&previous.tasks[j];break;}
    }
    if(!old) {
      if(c.idle) {r.error="Idle task baseline unavailable";return r;}
      continue; // A newly created task has no comparable counter baseline.
    }
    const uint32_t consumed=uint32_t(c.runtime-old->runtime);
    if(consumed<=total)r.taskPct[i]=100.0f*float(consumed)/float(capacity);
    if(c.idle) {
      if(!old->idle) {r.error="Idle task identity changed";return r;}
      ++idleCount;idle+=consumed;
    }
  }
  if(idleCount!=coreCount || idle>capacity) {r.error="Idle accounting unavailable or inconsistent";return r;}
  r.busyPct=100.0f*(1.0f-float(idle)/float(capacity));
  r.valid=true;r.error="";return r;
}
}
