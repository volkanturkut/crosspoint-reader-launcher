#include <HalClock.h>

#include <cstdlib>
#include <cstring>
#include <ctime>

HalClock halClock;

void HalClock::setTimezone(const char* posixTz) {
  if (posixTz && *posixTz) setenv("TZ", posixTz, 1);
  tzset();
}

bool HalClock::utcNow(time_t& out) const {
  out = time(nullptr);
  return out > 0;
}

bool HalClock::localTime(struct tm& out) const {
  const time_t now = time(nullptr);
  if (now <= 0) return false;
  localtime_r(&now, &out);
  return true;
}

bool HalClock::formatTime(char* buf, size_t bufSize, bool use12Hour) const {
  if (!buf || bufSize == 0) return false;
  struct tm tmNow;
  if (!localTime(tmNow)) {
    buf[0] = '\0';
    return false;
  }
  if (use12Hour) {
    int hour = tmNow.tm_hour % 12;
    if (hour == 0) hour = 12;
    std::snprintf(buf, bufSize, "%d:%02d %s", hour, tmNow.tm_min, tmNow.tm_hour < 12 ? "AM" : "PM");
  } else {
    std::snprintf(buf, bufSize, "%02d:%02d", tmNow.tm_hour, tmNow.tm_min);
  }
  return true;
}
