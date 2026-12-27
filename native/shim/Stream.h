// Arduino Stream base class for Android shims: a Print with timed reads. Only
// the surface third-party libraries (ArduinoJson) touch is provided.
#pragma once

#include <Print.h>

#include <cstdint>

class Stream : public Print {
 public:
  virtual int available() = 0;
  virtual int read() = 0;
  virtual int peek() = 0;
  virtual void flush() override {}
  void setTimeout(unsigned long timeout) { timeout_ = timeout; }
  unsigned long getTimeout() const { return timeout_; }

  size_t readBytes(char* buffer, size_t length) {
    size_t count = 0;
    while (count < length) {
      const int c = read();
      if (c < 0) break;
      buffer[count++] = static_cast<char>(c);
    }
    return count;
  }
  size_t readBytes(uint8_t* buffer, size_t length) { return readBytes(reinterpret_cast<char*>(buffer), length); }

 protected:
  unsigned long timeout_ = 1000;
};
