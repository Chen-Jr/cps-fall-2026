#include "TaskScheduler.h"

TaskScheduler::TaskScheduler() : m_taskCount(0) {
    for (uint8_t i = 0; i < MAX_TASKS; ++i) {
        m_tasks[i].name = nullptr;
        m_tasks[i].intervalMs = 0;
        m_tasks[i].lastRunMs = 0;
        m_tasks[i].callback = nullptr;
        m_tasks[i].enabled = false;
    }
}

bool TaskScheduler::addTask(const char* name, uint32_t intervalMs, TaskCallback callback, bool enabled) {
    if (m_taskCount >= MAX_TASKS || callback == nullptr) {
        return false;
    }

    m_tasks[m_taskCount].name = name;
    m_tasks[m_taskCount].intervalMs = intervalMs;
    m_tasks[m_taskCount].lastRunMs = millis();
    m_tasks[m_taskCount].callback = callback;
    m_tasks[m_taskCount].enabled = enabled;
    m_taskCount++;

    return true;
}

void TaskScheduler::run() {
    uint32_t now = millis();
    for (uint8_t i = 0; i < m_taskCount; ++i) {
        if (!m_tasks[i].enabled) continue;

        if ((uint32_t)(now - m_tasks[i].lastRunMs) >= m_tasks[i].intervalMs) {
            m_tasks[i].lastRunMs += m_tasks[i].intervalMs;
            // Guard against burst runs if system fell behind due to long blocking event
            if ((uint32_t)(now - m_tasks[i].lastRunMs) >= m_tasks[i].intervalMs) {
                m_tasks[i].lastRunMs = now;
            }
            m_tasks[i].callback();
        }
    }
}
