#pragma once
// Android stand-in for the ESP32 hardware RNG.
#include <cstdint>
#include <cstdlib>

inline uint32_t esp_random() {
  static uint64_t state = 0x9E3779B97F4A7C15ull ^ static_cast<uint64_t>(reinterpret_cast<uintptr_t>(&state));
  state ^= state << 13;
  state ^= state >> 7;
  state ^= state << 17;
  return static_cast<uint32_t>(state);
}
inline void esp_fill_random(void* buf, size_t len) {
  auto* p = static_cast<uint8_t*>(buf);
  for (size_t i = 0; i < len; i++) p[i] = static_cast<uint8_t>(esp_random());
}
