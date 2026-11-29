#pragma once
#include <Arduino.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <cstring>
#include "PlantTaskAccounting.h"

namespace plant {
struct TaskInfo {
  char name[24]{};
  uint32_t priority=0;
  uint32_t stackHighWater=0; // Bytes on this ESP32-C3 port (StackType_t is uint8_t).
  float cpuPct=NAN;
};
struct TaskReport {
  bool available=false,intervalValid=false;
  uint32_t intervalMs=0;
  float busyPct=NAN;
  size_t count=0;
  const char* error="Task accounting unavailable";
  TaskInfo tasks[TASK_LIMIT]{};
};

class TaskMonitor {
  bool havePrevious=false;
  TaskCounterSnapshot previous{};
public:
  // Debug snapshot only. Caller must establish that the pump is OFF first.
  // Snapshotting suspends the scheduler; never call it from the pump timer callback.
  TaskReport capture() {
    TaskReport report;
#if configUSE_TRACE_FACILITY && configGENERATE_RUN_TIME_STATS
    if(uxTaskGetNumberOfTasks()>TASK_LIMIT) {
      havePrevious=false;report.error="Task count exceeds 24 entry snapshot capacity";return report;
    }
    TaskStatus_t raw[TASK_LIMIT]{};
    TaskCounterSnapshot current{};
    configRUN_TIME_COUNTER_TYPE total=0;
    // uxTaskGetSystemState also suspends internally. Suspension is nestable.
    // Retain the outer suspension until task name pointers have been copied.
    vTaskSuspendAll();
    current.wallMs=uint32_t(uint64_t(esp_timer_get_time())/1000);
    const UBaseType_t count=uxTaskGetSystemState(raw,TASK_LIMIT,&total);
    current.count=size_t(count);current.total=uint32_t(total);
    if(count && count<=TASK_LIMIT) {
      report.count=size_t(count);
      for(size_t i=0;i<report.count;++i) {
        const char* source=raw[i].pcTaskName;
        if(source) {
          size_t k=0;
          for(;k<sizeof(report.tasks[i].name)-1 && source[k];++k)report.tasks[i].name[k]=source[k];
          report.tasks[i].name[k]='\0';
        }
        report.tasks[i].priority=uint32_t(raw[i].uxCurrentPriority);
        report.tasks[i].stackHighWater=uint32_t(raw[i].usStackHighWaterMark);
        current.tasks[i].id=uint32_t(raw[i].xTaskNumber);
        current.tasks[i].runtime=uint32_t(raw[i].ulRunTimeCounter);
        current.tasks[i].idle=std::strncmp(report.tasks[i].name,"IDLE",4)==0;
      }
    }
    xTaskResumeAll();
    if(!report.count) {
      havePrevious=false;report.error="Task snapshot failed or capacity changed";return report;
    }
    report.available=true;
    report.error="Baseline captured; request again after at least 1 second";
    if(havePrevious) {
      const TaskAccountingResult result=accountTasks(previous,current,configNUMBER_OF_CORES);
      report.intervalValid=result.valid;report.intervalMs=result.intervalMs;
      report.busyPct=result.busyPct;
      report.error=result.valid?"Average CPU busy across all cores":result.error;
      if(result.valid)for(size_t i=0;i<report.count;++i)report.tasks[i].cpuPct=result.taskPct[i];
    }
    previous=current;havePrevious=true;
#else
    report.error="This build disables FreeRTOS trace or runtime statistics";
#endif
    return report;
  }
};
}
