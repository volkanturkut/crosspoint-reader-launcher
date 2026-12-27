#pragma once
// Android stand-in for the ESP-IDF eFuse API. Phones have no eFuse user data
// block; reads report failure so firmware code falls back to "no serial".
#include <esp_err.h>

#include <cstddef>
#include <cstdint>

typedef enum {
  ESP_EFUSE_USER_DATA = 0,
  ESP_EFUSE_MAC_FACTORY = 1,
} esp_efuse_block_t;

inline esp_err_t esp_efuse_read_field_blob(esp_efuse_block_t, void*, size_t) { return ESP_FAIL; }
inline esp_err_t esp_efuse_read_field_cnt(void*, size_t*) { return ESP_FAIL; }
