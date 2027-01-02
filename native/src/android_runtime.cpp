// Android runtime shims for the Arduino/ESP32 environment the CrossPoint
// firmware was written for: clocks, heap reporting, Serial, logging.
#include <Arduino.h>

#include <android/log.h>
#if defined(__ANDROID__)
#include <sys/system_properties.h>
#endif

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

// Real phone memory: MemTotal / MemAvailable from /proc/meminfo, cached 500 ms.
namespace {
struct ProcMem {
  uint64_t total;
  uint64_t available;
};
ProcMem procMem() {
  static std::atomic<uint64_t> cachedAtUs{0};
  static std::atomic<uint64_t> total{0};
  static std::atomic<uint64_t> avail{0};
  const uint64_t nowUs = nowNs() / 1000ull;
  const uint64_t at = cachedAtUs.load(std::memory_order_relaxed);
  if (at != 0 && nowUs - at < 500000ull) return {total.load(std::memory_order_relaxed), avail.load(std::memory_order_relaxed)};
  uint64_t t = 0, a = 0;
  FILE* f = std::fopen("/proc/meminfo", "rb");
  if (f) {
    char line[160];
    while (std::fgets(line, sizeof(line), f)) {
      unsigned long kb = 0;
      if (std::sscanf(line, "MemTotal: %lu kB", &kb) == 1) t = static_cast<uint64_t>(kb) * 1024ull;
      else if (std::sscanf(line, "MemAvailable: %lu kB", &kb) == 1) a = static_cast<uint64_t>(kb) * 1024ull;
    }
    std::fclose(f);
  }
  if (t == 0) t = 256ull * 1024ull * 1024ull;
  if (a == 0 || a > t) a = t;
  total.store(t, std::memory_order_relaxed);
  avail.store(a, std::memory_order_relaxed);
  cachedAtUs.store(nowUs, std::memory_order_relaxed);
  return {t, a};
}
uint32_t clamp32(uint64_t v) { return v > 0xFFFFFFFFull ? 0xFFFFFFFFu : static_cast<uint32_t>(v); }
}  // namespace

uint32_t EspClass::getFreeHeap() const { return clamp32(procMem().available); }
uint32_t EspClass::getMaxAllocHeap() const { return clamp32(procMem().available / 2); }
uint32_t EspClass::getMinFreeHeap() const { return clamp32(procMem().available); }
uint32_t EspClass::getHeapSize() const { return clamp32(procMem().total); }
uint32_t EspClass::getCpuFreqMHz() const { return 180; }
const char* EspClass::getChipModel() const {
#if defined(__ANDROID__)
  // Real phone model (e.g. "SM-A750FN"); cached, system properties are static.
  static char model[64] = {0};
  if (model[0] == '\0') {
    char prop[PROP_VALUE_MAX] = {0};
    if (__system_property_get("ro.product.model", prop) > 0) {
      std::snprintf(model, sizeof(model), "%s", prop);
    } else {
      std::snprintf(model, sizeof(model), "%s", "Android");
    }
  }
  return model;
#else
  return "Android";
#endif
}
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
