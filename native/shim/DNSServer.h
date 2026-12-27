// Arduino-ESP32 DNSServer API (captive portal responder for the firmware's AP
// mode), implemented on Android in native/src/dns_server.cpp. Note: Android
// apps cannot bind port 53, so start() fails there and the captive portal is
// not available; the AP screen's IP/URL still works.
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
  DNSServer();
  ~DNSServer();
  bool start(uint16_t port, const String& domainName, const IPAddress& resolvedIP);
  void stop();
  void processNextRequest();
  void setErrorReplyCode(const DNSReplyCode& code) { _errorReplyCode = code; }

 private:
  uint16_t _port = 53;
  String _domainName;
  IPAddress _resolvedIP;
  DNSReplyCode _errorReplyCode = DNSReplyCode::NoError;
  int _sock = -1;
};
