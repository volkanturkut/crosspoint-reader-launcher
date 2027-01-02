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

// Defined in native/src/wifi_bridge.cpp: the phone's real Wi-Fi MAC (from
// NetworkInterface.getHardwareAddress() in WifiBridge.java), or a stable
// locally-administered fallback when Android hides it.
esp_err_t esp_read_mac(uint8_t* mac, int iface);
inline esp_err_t esp_efuse_mac_get_default(uint8_t* mac) { return esp_read_mac(mac, ESP_MAC_WIFI_STA); }
