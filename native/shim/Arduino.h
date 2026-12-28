// Minimal Arduino compatibility layer for building the CrossPoint Reader
// firmware natively on Android (arm64-v8a).
#pragma once

#include <Print.h>
#include <Stream.h>
#include <WString.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <algorithm>
#include <cassert>
#include <cctype>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

typedef bool boolean;

// ---------------------------------------------------------------- time
// Arduino's millis()/micros() return unsigned long; the firmware logs them with
// %lu, so the type must be LP64-sized on aarch64 (uint32_t printed garbage).
unsigned long millis();
unsigned long micros();
void delay(uint32_t ms);
void delayMicroseconds(uint32_t us);
void yield();

// ---------------------------------------------------------------- ESP object
struct EspClass {
  uint32_t getFreeHeap() const;
  uint32_t getMaxAllocHeap() const;
  uint32_t getMinFreeHeap() const;
  uint32_t getHeapSize() const;
  uint32_t getCpuFreqMHz() const;
  const char* getChipModel() const;
  uint32_t getChipRevision() const;
  uint32_t getFlashChipSize() const;
  uint32_t getFlashChipRealSize() const;
  uint32_t getSketchSize() const;
  uint32_t getFreeSketchSpace() const;
  void restart();
};
extern EspClass ESP;

// ---------------------------------------------------------------- Serial
class UsbSerialShim : public Print {
 public:
  void begin(unsigned long) {}
  void setTxTimeoutMs(uint32_t) {}
  void end() {}
  int available() { return 0; }
  int read() { return -1; }
  String readStringUntil(char) { return String(); }
  size_t write(uint8_t c) override;
  size_t write(const uint8_t* buf, size_t n) override;
  void flush() override {}
  operator bool() const { return true; }
};
extern UsbSerialShim Serial;
using HardwareSerial = UsbSerialShim;

// ---------------------------------------------------------------- GPIO (no pins on a phone)
#define INPUT 0
#define OUTPUT 1
#define INPUT_PULLUP 2
#define LOW 0
#define HIGH 1
inline void pinMode(int, int) {}
inline void digitalWrite(int, int) {}
inline int digitalRead(int) { return LOW; }
inline void analogWrite(int, int) {}

// ---------------------------------------------------------------- math helpers
#ifndef constrain
#define constrain(amt, low, high) ((amt) < (low) ? (low) : ((amt) > (high) ? (high) : (amt)))
#endif
#define PROGMEM
#define PGM_P const char*
#define PGM_VOID_P const void*
#define pgm_read_byte(addr) (*(const uint8_t*)(addr))
#define pgm_read_word(addr) (*(const uint16_t*)(addr))
#define pgm_read_dword(addr) (*(const uint32_t*)(addr))
#define pgm_read_ptr(addr) (*(const void* const*)(addr))
#define F(s) (s)
#define FPSTR(p) (p)
#define strcpy_P strcpy
#define memcpy_P memcpy
#define strlen_P strlen
#define snprintf_P snprintf
#define sprintf_P sprintf

#ifndef DECIMAL
#define DECIMAL 10
#define HEX 16
#define BIN 2
#endif

#ifndef PI
#define PI 3.1415926535897932384626433832795
#endif
#ifndef radians
#define radians(deg) ((deg) * DEG_TO_RAD)
#define DEG_TO_RAD 0.017453292519943295769236907684886
#endif

// Arduino's random(max) / random(min, max) helpers. bionic declares random(void)
// returning long; the overloads below add the bounded forms the firmware uses.
inline long random(long howbig) {
  if (howbig <= 0) return 0;
  static uint64_t state = 0x2545F4914F6CDD1Dull ^ static_cast<uint64_t>(millis());
  state ^= state << 13;
  state ^= state >> 7;
  state ^= state << 17;
  return static_cast<long>(state % static_cast<uint64_t>(howbig));
}
inline long random(long howsmall, long howbig) {
  if (howsmall >= howbig) return howsmall;
  return random(howbig - howsmall) + howsmall;
}
inline void randomSeed(unsigned long seed) { (void)seed; }

inline char* itoa(int value, char* str, int base) {
  if (base == 16)
    std::snprintf(str, 32, "%x", (unsigned)value);
  else if (base == 2) {
    char tmp[33];
    int i = 0;
    unsigned v = (unsigned)value;
    do {
      tmp[i++] = (char)('0' + (v & 1));
      v >>= 1;
    } while (v && i < 32);
    for (int j = 0; j < i; j++) str[j] = tmp[i - 1 - j];
    str[i] = 0;
  } else
    std::snprintf(str, 32, "%d", value);
  return str;
}
