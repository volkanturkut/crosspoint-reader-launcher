// Arduino Client base class for Android shims (WiFiClient / SecureClient). The
// virtual surface mirrors Arduino-ESP32's core so SecureNet compiles unchanged.
#pragma once

#include <Print.h>
#include <WiFi.h>

#include <cstddef>
#include <cstdint>

class Client : public Print {
 public:
  virtual ~Client() = default;
  virtual int connect(IPAddress ip, uint16_t port) = 0;
  virtual int connect(const char* host, uint16_t port) = 0;
  virtual size_t write(uint8_t b) = 0;
  virtual size_t write(const uint8_t* buf, size_t size) = 0;
  virtual int available() = 0;
  virtual int read() = 0;
  virtual int read(uint8_t* buf, size_t size) = 0;
  virtual int peek() = 0;
  virtual void flush() = 0;
  virtual void stop() = 0;
  virtual uint8_t connected() = 0;
  virtual operator bool() = 0;
  virtual void setTimeout(unsigned long timeoutMs) { _timeoutMs = timeoutMs; }
  unsigned long getTimeout() const { return _timeoutMs; }
  void setNoDelay(bool) {}

 protected:
  unsigned long _timeoutMs = 10000;
};
