// Compile-time stand-in for the ESP-IDF OTA API (see esp_partition.h).
#pragma once

#include <esp_partition.h>

typedef uint32_t esp_ota_handle_t;
#define OTA_SIZE_UNKNOWN 0xffffffffu
#define OTA_WITH_SEQUENTIAL_WRITES 0xfffffffeu
#define ESP_ERR_OTA_VALIDATE_FAILED 0x1505

inline const esp_partition_t* esp_ota_get_running_partition() { return nullptr; }
inline const esp_partition_t* esp_ota_get_next_update_partition(const esp_partition_t*) { return nullptr; }
inline esp_err_t esp_ota_begin(const esp_partition_t*, size_t, esp_ota_handle_t*) { return ESP_ERR_NOT_SUPPORTED; }
inline esp_err_t esp_ota_write(esp_ota_handle_t, const void*, size_t) { return ESP_ERR_NOT_SUPPORTED; }
inline esp_err_t esp_ota_end(esp_ota_handle_t) { return ESP_ERR_NOT_SUPPORTED; }
inline esp_err_t esp_ota_abort(esp_ota_handle_t) { return ESP_ERR_NOT_SUPPORTED; }
inline esp_err_t esp_ota_set_boot_partition(const esp_partition_t*) { return ESP_ERR_NOT_SUPPORTED; }
inline esp_err_t esp_ota_get_partition_description(const esp_partition_t*, void*) { return ESP_ERR_NOT_SUPPORTED; }
