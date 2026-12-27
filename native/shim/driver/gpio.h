#pragma once
// Host/Android stub for the ESP-IDF GPIO driver: no pins exist on a phone.
#include <cstdint>

typedef int esp_err_t;
typedef int gpio_num_t;
typedef enum { GPIO_MODE_DISABLE = 0 } gpio_mode_t;
#ifndef ESP_OK
#define ESP_OK 0
#endif
inline esp_err_t gpio_hold_dis(gpio_num_t) { return ESP_OK; }
inline esp_err_t gpio_hold_en(gpio_num_t) { return ESP_OK; }
inline esp_err_t gpio_set_level(gpio_num_t, uint32_t) { return ESP_OK; }
inline esp_err_t gpio_set_direction(gpio_num_t, gpio_mode_t) { return ESP_OK; }
inline esp_err_t gpio_deep_sleep_hold_dis() { return ESP_OK; }
inline esp_err_t gpio_deep_sleep_hold_en() { return ESP_OK; }
