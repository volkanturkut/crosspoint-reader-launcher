#pragma once
// Android HalClock: the phone's system clock replaces the ESP32 RTC chip.
#include <Arduino.h>

#include <ctime>

class HalClock {
 public:
  void begin() {}
  bool isAvailable() const { return true; }
  void setTimezone(const char* posixTz);
  bool utcNow(time_t& out) const;
  bool localTime(struct tm& out) const;
  bool formatTime(char* buf, size_t bufSize, bool use12Hour = false) const;
  bool syncFromNTP() { return true; }
};

extern HalClock halClock;
