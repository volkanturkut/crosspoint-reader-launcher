// Arduino-ESP32 mDNS responder API, implemented on Android by
// native/src/mdns_responder.cpp (a small RFC 6762 responder on 224.0.0.251:5353
// advertising <hostname>.local with an A record and the _http._tcp service).
#pragma once

#include <Arduino.h>

#include <cstdint>

class MDNSResponder {
 public:
  // Starts the responder for <hostname>.local. Returns true when the socket is up.
  bool begin(const char* hostname = nullptr);
  void end();
  // Advertises <service>.<proto>.local (e.g. "http", "tcp") on the HTTP server's port.
  void addService(const char* service, const char* proto, uint16_t port, const char* instanceName = nullptr);
  void addTxt(const char*) {}
  void addTxt(const char*, const char*) {}
  void enableArduino(uint16_t, bool = false) {}
  void setInstanceName(const char*) {}
  void setHostname(const char*) {}
  // Port of the firmware's HTTP server, used for the SRV record (set by the
  // WebServer shim when it binds; 80 when not set).
  static void setHttpPort(uint16_t port);
};

extern MDNSResponder MDNS;
