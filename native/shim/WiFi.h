// Android port of the Arduino-ESP32 WiFi library.
//
// Backed by the phone's real Wi-Fi through JNI (see app/.../WifiBridge.java and
// native/src/wifi_bridge.cpp): status, IP, SSID/BSSID, RSSI, channel, scanning
// and joining networks (system WifiNetworkSpecifier prompt) all reflect the
// Android device. softAP() starts Android's local-only hotspot (the system
// chooses the SSID/passphrase; softAPSSID()/softAPPassword() report it).
#pragma once

#include <Arduino.h>

#include <cstdint>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

typedef enum {
  WL_NO_SHIELD = 255,
  WL_IDLE_STATUS = 0,
  WL_NO_SSID_AVAIL = 1,
  WL_SCAN_COMPLETED = 2,
  WL_CONNECTED = 3,
  WL_CONNECT_FAILED = 4,
  WL_CONNECTION_LOST = 5,
  WL_DISCONNECTED = 6,
} wl_status_t;

typedef enum {
  WIFI_MODE_NULL = 0,
  WIFI_MODE_STA = 1,
  WIFI_MODE_AP = 2,
  WIFI_MODE_APSTA = 3,
  WIFI_OFF = 0,
  WIFI_STA = 1,
  WIFI_AP = 2,
  WIFI_AP_STA = 3,
} wifi_mode_t;

typedef enum {
  WIFI_POWER_19_5dBm = 78,
  WIFI_PS_NONE = 0,
  WIFI_PS_MIN_MODEM = 1,
  WIFI_PS_MAX_MODEM = 2,
} wifi_ps_type_t;

typedef enum {
  WIFI_AUTH_OPEN = 0,
  WIFI_AUTH_WEP = 1,
  WIFI_AUTH_WPA_PSK = 2,
  WIFI_AUTH_WPA2_PSK = 3,
  WIFI_AUTH_WPA_WPA2_PSK = 4,
  WIFI_AUTH_WPA2_ENTERPRISE = 5,
  WIFI_AUTH_WPA3_PSK = 6,
} wifi_auth_mode_t;

typedef enum {
  WIFI_SCAN_RUNNING = -1,
  WIFI_SCAN_FAILED = -2,
} wifi_scan_status_t;

typedef enum {
  WIFI_ALL_CHANNEL_SCAN = 0,
  WIFI_FAST_SCAN = 1,
} wifi_scan_method_t;

typedef enum {
  WIFI_CONNECT_AP_BY_SIGNAL = 0,
  WIFI_CONNECT_AP_BY_SECURITY = 1,
} wifi_sort_method_t;

typedef enum {
  ARDUINO_EVENT_WIFI_READY = 0,
  ARDUINO_EVENT_WIFI_SCAN_DONE = 1,
  ARDUINO_EVENT_WIFI_STA_START = 2,
  ARDUINO_EVENT_WIFI_STA_STOP = 3,
  ARDUINO_EVENT_WIFI_STA_CONNECTED = 4,
  ARDUINO_EVENT_WIFI_STA_DISCONNECTED = 5,
  ARDUINO_EVENT_WIFI_STA_GOT_IP = 6,
  ARDUINO_EVENT_WIFI_AP_START = 7,
  ARDUINO_EVENT_WIFI_AP_STOP = 8,
  ARDUINO_EVENT_WIFI_AP_STACONNECTED = 9,
  ARDUINO_EVENT_WIFI_AP_STADISCONNECTED = 10,
} arduino_event_id_t;

struct arduino_event_info_t {};

// ESP-IDF Wi-Fi driver error codes / protocol flags used by the firmware.
typedef int esp_err_t;
#ifndef ESP_OK
#define ESP_OK 0
#define ESP_FAIL -1
#endif
#define ESP_ERR_WIFI_NOT_STARTED 0x3003
#define WIFI_PROTOCOL_11B 1
#define WIFI_PROTOCOL_11G 2
#define WIFI_PROTOCOL_11N 4

inline esp_err_t esp_wifi_set_ps(wifi_ps_type_t) { return ESP_OK; }
inline esp_err_t esp_wifi_get_ps(wifi_ps_type_t* mode) {
  if (mode) *mode = WIFI_PS_NONE;
  return ESP_OK;
}
inline esp_err_t esp_wifi_set_max_tx_power(int8_t) { return ESP_OK; }
inline esp_err_t esp_wifi_set_protocol(int, uint8_t) { return ESP_OK; }
inline esp_err_t esp_wifi_stop() { return ESP_OK; }
inline esp_err_t esp_wifi_start() { return ESP_OK; }

class IPAddress {
 public:
  IPAddress() = default;
  IPAddress(uint8_t a, uint8_t b, uint8_t c, uint8_t d) : v_{a, b, c, d} {}
  explicit IPAddress(const char* dotted) {
    unsigned a = 0, b = 0, c = 0, d = 0;
    if (dotted && std::sscanf(dotted, "%u.%u.%u.%u", &a, &b, &c, &d) == 4) {
      v_[0] = static_cast<uint8_t>(a);
      v_[1] = static_cast<uint8_t>(b);
      v_[2] = static_cast<uint8_t>(c);
      v_[3] = static_cast<uint8_t>(d);
    }
  }
  String toString() const {
    char buf[20];
    std::snprintf(buf, sizeof(buf), "%u.%u.%u.%u", v_[0], v_[1], v_[2], v_[3]);
    return String(buf);
  }
  uint8_t operator[](int i) const { return i >= 0 && i < 4 ? v_[i] : 0; }
  explicit operator bool() const { return v_[0] || v_[1] || v_[2] || v_[3]; }
  bool operator==(const IPAddress& o) const {
    return v_[0] == o.v_[0] && v_[1] == o.v_[1] && v_[2] == o.v_[2] && v_[3] == o.v_[3];
  }
  bool operator!=(const IPAddress& o) const { return !(*this == o); }
  uint32_t v4() const { return (uint32_t(v_[0]) << 24) | (uint32_t(v_[1]) << 16) | (uint32_t(v_[2]) << 8) | v_[3]; }
  IPAddress& operator=(uint32_t addr) {
    v_[0] = addr >> 24;
    v_[1] = addr >> 16;
    v_[2] = addr >> 8;
    v_[3] = addr;
    return *this;
  }

 private:
  uint8_t v_[4] = {0, 0, 0, 0};
};

class WiFiClass {
 public:
  using EventHandler = std::function<void(arduino_event_id_t, arduino_event_info_t)>;

  struct ScanEntry {
    std::string ssid;
    std::string bssid;
    int32_t rssi = 0;
    int32_t channel = 0;
    uint8_t auth = WIFI_AUTH_OPEN;
  };

  wl_status_t status();
  wifi_mode_t getMode() { return mode_; }
  bool mode(wifi_mode_t m);
  bool begin(const char* ssid, const char* passphrase = nullptr, int32_t channel = 0, const uint8_t* bssid = nullptr,
             bool connect = true, int32_t scanMethod = 0);
  bool disconnect(bool wifioff = false, bool eraseap = false);
  // Access point: Android's local-only hotspot. The system picks its own SSID
  // and passphrase, so softAPSSID()/softAPPassword() report what was actually
  // created (the firmware's AP screen shows these instead of its fixed name).
  bool softAP(const char* ssid = nullptr, const char* passphrase = nullptr, int channel = 1, int ssid_hidden = 0,
              int max_connection = 4, bool ftm_responder = false);
  bool softAPdisconnect(bool wifioff = false);
  IPAddress localIP();
  IPAddress softAPIP();
  String softAPSSID();
  String softAPPassword();
  int RSSI();
  int RSSI(uint8_t i);
  String SSID();
  String SSID(uint8_t i);
  uint8_t* BSSID();
  uint8_t* BSSID(uint8_t i);
  void BSSID(uint8_t* out);
  int32_t channel();
  int32_t channel(uint8_t i);
  uint8_t encryptionType();
  uint8_t encryptionType(uint8_t i);
  String macAddress();
  bool setHostname(const char*) { return true; }
  const char* getHostname() { return "crosspoint"; }
  bool persistent(bool) { return true; }
  bool setSleep(bool) { return true; }
  bool setAutoReconnect(bool) { return true; }
  bool setScanMethod(wifi_scan_method_t) { return true; }
  bool setSortMethod(wifi_sort_method_t) { return true; }
  int16_t scanNetworks(bool async = false, bool showHidden = false, bool passive = false, uint32_t maxMs = 0);
  int16_t scanComplete();
  void scanDelete();

  void onEvent(EventHandler handler, arduino_event_id_t = ARDUINO_EVENT_WIFI_READY) { events_.push_back(handler); }
  // Legacy arduino_event_t* callback overload (Arduino-ESP32 core 2.x API).
  struct arduino_event_t {
    arduino_event_id_t event_id = ARDUINO_EVENT_WIFI_READY;
    arduino_event_info_t event_info{};
  };
  void onEvent(std::function<void(arduino_event_t*)>, arduino_event_id_t = ARDUINO_EVENT_WIFI_READY) {}

 private:
  wifi_mode_t mode_ = WIFI_MODE_NULL;
  std::vector<EventHandler> events_;
};

extern WiFiClass WiFi;
