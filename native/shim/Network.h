// Android port of the Arduino-ESP32 Network library (DNS resolution).
// Implemented in native/src/wifi_bridge.cpp with getaddrinfo().
#pragma once

#include <WiFi.h>

class NetworkClass {
 public:
  int hostByName(const char* host, IPAddress& out);
};

extern NetworkClass Network;
