#pragma once
// Android stand-in for the ESP-IDF task watchdog: Android's own ANR/watchdog
// covers hangs; firmware loops just reset a counter.
#include <esp_err.h>

typedef struct {
  int timeout;
  bool idle_core_mask;
  bool trigger_panic;
} esp_task_wdt_config_t;

inline esp_err_t esp_task_wdt_reset() { return ESP_OK; }
inline esp_err_t esp_task_wdt_add(void*) { return ESP_OK; }
inline esp_err_t esp_task_wdt_delete(void*) { return ESP_OK; }
inline esp_err_t esp_task_wdt_init(uint32_t, bool) { return ESP_OK; }
inline esp_err_t esp_task_wdt_init(const esp_task_wdt_config_t*) { return ESP_OK; }
inline esp_err_t esp_task_wdt_reconfigure(const esp_task_wdt_config_t*) { return ESP_OK; }
inline esp_err_t esp_task_wdt_deinit() { return ESP_OK; }
inline esp_err_t esp_task_wdt_status(void*) { return ESP_ERR_NOT_FOUND; }
inline bool esp_task_wdt_isr_user_handler_triggered() { return false; }
