#pragma once
#include "Arduino.h"
typedef int gpio_num_t; inline void gpio_hold_dis(gpio_num_t){} inline void gpio_hold_en(gpio_num_t){} inline void gpio_deep_sleep_hold_en(){}
typedef enum {ESP_RST_UNKNOWN,ESP_RST_POWERON,ESP_RST_EXT,ESP_RST_SW,ESP_RST_PANIC,ESP_RST_INT_WDT,ESP_RST_TASK_WDT,ESP_RST_WDT,ESP_RST_DEEPSLEEP,ESP_RST_BROWNOUT} esp_reset_reason_t;
esp_reset_reason_t esp_reset_reason();
void esp_sleep_enable_timer_wakeup(uint64_t us); void esp_light_sleep_start(); [[noreturn]] void esp_deep_sleep_start();
typedef int portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED 0
inline void portENTER_CRITICAL(portMUX_TYPE*){} inline void portEXIT_CRITICAL(portMUX_TYPE*){}
inline void configTzTime(const char* tz,const char*,const char*){ setenv("TZ",tz,1); tzset(); }
