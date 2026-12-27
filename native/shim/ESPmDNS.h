// Compile-time stand-in for the Arduino-ESP32 mDNS responder (Calibre wireless
// connect advertises over mDNS; Android has no mDNS bridge).
#pragma once

#include <Arduino.h>

#include <functional>

class MDNSResponder {
 public:
  bool begin(const char* = nullptr) { return false; }
  void end() {}
  void addService(const char*, const char*, uint16_t, const char* = nullptr) {}
  void addTxt(const char*) {}
  void addTxt(const char*, const char*) {}
  void enableArduino(uint16_t, bool = false) {}
  void setInstanceName(const char*) {}
  void setHostname(const char*) {}
};

extern MDNSResponder MDNS;
