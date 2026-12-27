#pragma once
// Android stand-in for ESP-IDF system helpers used by the firmware UI.
#include <Arduino.h>
#include <esp_err.h>

#include <cstdint>

typedef enum {
  ESP_RST_UNKNOWN = 0,
  ESP_RST_POWERON = 1,
  ESP_RST_EXT = 2,
  ESP_RST_SW = 3,
  ESP_RST_PANIC = 4,
  ESP_RST_INT_WDT = 5,
  ESP_RST_TASK_WDT = 6,
  ESP_RST_WDT = 7,
  ESP_RST_DEEPSLEEP = 8,
  ESP_RST_BROWNOUT = 9,
  ESP_RST_SDIO = 10,
} esp_reset_reason_t;

// An Android app launch is the equivalent of a power-on boot.
inline esp_reset_reason_t esp_reset_reason() { return ESP_RST_POWERON; }
inline uint32_t esp_get_free_heap_size() { return ESP.getFreeHeap(); }
inline uint32_t esp_get_minimum_free_heap_size() { return ESP.getMinFreeHeap(); }
inline const char* esp_get_idf_version() { return "android-port"; }
[[noreturn]] inline void esp_restart() { std::abort(); }
