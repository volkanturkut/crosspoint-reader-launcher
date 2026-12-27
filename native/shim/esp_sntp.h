// Android stand-in for the ESP-IDF SNTP helper: the phone's system clock is
// already NTP-synchronised, so SNTP calls are no-ops.
#pragma once

#include <sys/time.h>
#include <time.h>

#include <cstdint>
#include <cstdlib>

typedef void (*sntp_sync_time_cb_t)(struct timeval* tv);

inline void sntp_set_time_sync_notification_cb(sntp_sync_time_cb_t) {}
inline bool esp_sntp_enabled() { return false; }
inline void sntp_setoperatingmode(int) {}
inline void sntp_setservername(int, const char*) {}
inline void sntp_init() {}
inline void esp_sntp_stop() {}
inline void esp_sntp_init() {}
#define SNTP_OPMODE_POLL 0
typedef enum {
  SNTP_SYNC_STATUS_RESET = 0,
  SNTP_SYNC_STATUS_COMPLETED = 1,
  SNTP_SYNC_STATUS_IN_PROGRESS = 2,
} sntp_sync_status_t;
// The phone's clock is always synchronised.
inline sntp_sync_status_t sntp_get_sync_status() { return SNTP_SYNC_STATUS_COMPLETED; }
inline void sntp_set_sync_status(sntp_sync_status_t) {}
// Arduino-ESP32's configTzTime(): set the timezone and start SNTP (no-op here).
inline void configTzTime(const char* tz, const char* = nullptr, const char* = nullptr, const char* = nullptr) {
  if (tz) setenv("TZ", tz, 1);
  tzset();
}
