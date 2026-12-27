// Compile-time stand-in for the Arduino-ESP32 DNSServer (captive portal for the
// file-transfer AP mode; not available on Android).
#pragma once

#include <Arduino.h>
#include <WiFi.h>

enum class DNSReplyCode {
  NoError = 0,
  FormError = 1,
  ServerFailure = 2,
  NonExistentDomain = 3,
  NotImplemented = 4,
  Refused = 5,
  YXDomain = 6,
  YXRRSet = 7,
  NXRRSet = 8,
};

class DNSServer {
 public:
  bool start(uint16_t, const String&, const IPAddress&) { return false; }
  void stop() {}
  void processNextRequest() {}
  void setErrorReplyCode(const DNSReplyCode&) {}
};
