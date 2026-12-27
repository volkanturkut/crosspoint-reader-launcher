#pragma once
// Host/Android stub for esp_rom_sys.h.
#include <cstdarg>
#include <cstdio>
inline void esp_rom_printf(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  std::vfprintf(stderr, fmt, ap);
  va_end(ap);
}
inline void esp_rom_delay_us(unsigned us) { (void)us; }
