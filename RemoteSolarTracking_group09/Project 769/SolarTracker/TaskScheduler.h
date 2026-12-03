#pragma once

#include <Arduino.h>

/**
 * @brief Lightweight individual non-blocking timer
 */
class NonBlockingTimer {
public:
    NonBlockingTimer(uint32_t intervalMs = 1000, bool enabled = true)
        : m_intervalMs(intervalMs), m_lastRunMs(0), m_enabled(enabled) {}

    void setInterval(uint32_t intervalMs) {
        m_intervalMs = intervalMs;
    }

    uint32_t getInterval() const {
        return m_intervalMs;
    }

    void setEnabled(bool enabled) {
        m_enabled = enabled;
    }

    bool isEnabled() const {
        return m_enabled;
    }

    void reset() {
        m_lastRunMs = millis();
    }

    /**
     * @brief Checks if timer has elapsed. If true, automatically updates lastRunMs.
     * Guaranteed safe against 32-bit millis() rollover (~49.7 days).
     */
    bool check() {
        if (!m_enabled) return false;
        uint32_t now = millis();
        if ((uint32_t)(now - m_lastRunMs) >= m_intervalMs) {
            m_lastRunMs += m_intervalMs;
            // Prevent burst runs if system fell behind
            if ((uint32_t)(now - m_lastRunMs) >= m_intervalMs) {
                m_lastRunMs = now;
            }
            return true;
        }
        return false;
    }

private:
    uint32_t m_intervalMs;
    uint32_t m_lastRunMs;
    bool     m_enabled;
};

/**
 * @brief System Task Manager coordinating periodic intervals
 */
class TaskScheduler {
public:
    typedef void (*TaskCallback)();

    struct Task {
        const char*  name;
        uint32_t     intervalMs;
        uint32_t     lastRunMs;
        TaskCallback callback;
        bool         enabled;
    };

    static constexpr uint8_t MAX_TASKS = 10;

    TaskScheduler();

    bool addTask(const char* name, uint32_t intervalMs, TaskCallback callback, bool enabled = true);
    void run();

private:
    Task    m_tasks[MAX_TASKS];
    uint8_t m_taskCount;
};
