#pragma once
// Android stand-in for the ESP-IDF MAC helpers: report a stable fictitious
// device MAC for the "About" screen and device identifiers.
#include <cstdint>

typedef int esp_err_t;
#ifndef ESP_OK
#define ESP_OK 0
#endif
#define ESP_MAC_WIFI_STA 0
#define ESP_MAC_BT 1
#define ESP_MAC_ETH 2

inline esp_err_t esp_read_mac(uint8_t* mac, int) {
  if (!mac) return -1;
  static const uint8_t kMac[6] = {0x02, 0x43, 0x50, 0x41, 0x4E, 0x44};  // locally administered
  for (int i = 0; i < 6; i++) mac[i] = kMac[i];
  return ESP_OK;
}
inline esp_err_t esp_efuse_mac_get_default(uint8_t* mac) { return esp_read_mac(mac, ESP_MAC_WIFI_STA); }
