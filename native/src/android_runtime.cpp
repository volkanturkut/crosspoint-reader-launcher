// Android runtime shims for the Arduino/ESP32 environment the CrossPoint
// firmware was written for: clocks, heap reporting, Serial, logging.
#include <Arduino.h>

#include <android/log.h>

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <ctime>

static std::atomic<uint64_t> g_startNs{0};

static uint64_t nowNs() {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return static_cast<uint64_t>(ts.tv_sec) * 1000000000ull + static_cast<uint64_t>(ts.tv_nsec);
}

static uint64_t startNs() {
  uint64_t v = g_startNs.load(std::memory_order_relaxed);
  if (v == 0) {
    uint64_t n = nowNs();
    if (g_startNs.compare_exchange_strong(v, n)) return n;
  }
  return v;
}

unsigned long millis() { return static_cast<unsigned long>((nowNs() - startNs()) / 1000000ull); }
unsigned long micros() { return static_cast<unsigned long>((nowNs() - startNs()) / 1000ull); }

void delay(uint32_t ms) {
  if (ms == 0) return;
  struct timespec ts;
  ts.tv_sec = ms / 1000;
  ts.tv_nsec = static_cast<long>(ms % 1000) * 1000000L;
  nanosleep(&ts, nullptr);
}
void delayMicroseconds(uint32_t us) { delay((us + 999) / 1000); }
void yield() {}

EspClass ESP;
uint32_t EspClass::getFreeHeap() const { return 256u * 1024u * 1024u; }
uint32_t EspClass::getMaxAllocHeap() const { return 64u * 1024u * 1024u; }
uint32_t EspClass::getMinFreeHeap() const { return 128u * 1024u * 1024u; }
uint32_t EspClass::getHeapSize() const { return 512u * 1024u * 1024u; }
uint32_t EspClass::getCpuFreqMHz() const { return 180; }
const char* EspClass::getChipModel() const { return "Android"; }
uint32_t EspClass::getChipRevision() const { return 1; }
uint32_t EspClass::getFlashChipSize() const { return 0; }
uint32_t EspClass::getFlashChipRealSize() const { return 0; }
uint32_t EspClass::getSketchSize() const { return 0; }
uint32_t EspClass::getFreeSketchSpace() const { return 0; }
void EspClass::restart() { std::abort(); }

UsbSerialShim Serial;
size_t UsbSerialShim::write(uint8_t c) { return write(&c, 1); }
size_t UsbSerialShim::write(const uint8_t* buf, size_t n) {
  __android_log_print(ANDROID_LOG_DEBUG, "CrossPointSerial", "%.*s", static_cast<int>(n),
                      reinterpret_cast<const char*>(buf));
  return n;
}

void logPrintf(const char* level, const char* origin, const char* format, ...) {
  char msg[1024];
  va_list ap;
  va_start(ap, format);
  std::vsnprintf(msg, sizeof(msg), format, ap);
  va_end(ap);
  int prio = ANDROID_LOG_DEBUG;
  if (level[0] == 'E') prio = ANDROID_LOG_ERROR;
  else if (level[0] == 'I') prio = ANDROID_LOG_INFO;
  __android_log_print(prio, "CrossPoint", "%s/%s: %s", origin, level, msg);
}
