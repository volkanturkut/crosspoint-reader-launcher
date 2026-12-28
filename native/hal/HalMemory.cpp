#include <HalMemory.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <new>

// Real system memory from /proc/meminfo (MemTotal / MemAvailable), re-read at
// most every second so firmware cache heuristics and GET /api/status report
// the phone's actual free memory instead of a fixed number.
namespace {
struct MemInfo {
  size_t total = 0;
  size_t available = 0;
};
std::atomic<long long> g_memCacheNs{0};
std::atomic<size_t> g_memTotal{0};
std::atomic<size_t> g_memAvailable{0};

long long monoNs() {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return static_cast<long long>(ts.tv_sec) * 1000000000ll + ts.tv_nsec;
}

MemInfo readMemInfo() {
  const long long now = monoNs();
  const long long cachedAt = g_memCacheNs.load(std::memory_order_relaxed);
  if (cachedAt != 0 && now - cachedAt < 1000000000ll) {
    return {g_memTotal.load(std::memory_order_relaxed), g_memAvailable.load(std::memory_order_relaxed)};
  }
  MemInfo m;
  FILE* f = std::fopen("/proc/meminfo", "rb");
  if (f) {
    char line[160];
    while (std::fgets(line, sizeof(line), f)) {
      unsigned long kb = 0;
      if (std::sscanf(line, "MemTotal: %lu kB", &kb) == 1) m.total = static_cast<size_t>(kb) * 1024u;
      else if (std::sscanf(line, "MemAvailable: %lu kB", &kb) == 1) m.available = static_cast<size_t>(kb) * 1024u;
    }
    std::fclose(f);
  }
  if (m.total == 0) m.total = 256u * 1024u * 1024u;
  if (m.available == 0 || m.available > m.total) m.available = m.total;
  g_memTotal.store(m.total, std::memory_order_relaxed);
  g_memAvailable.store(m.available, std::memory_order_relaxed);
  g_memCacheNs.store(now, std::memory_order_relaxed);
  return m;
}
}  // namespace

void HalMemory::PsramDeleter::operator()(uint8_t* buffer) const { delete[] buffer; }

HalMemory::PsramBuffer HalMemory::allocatePsram(size_t bytes) {
  if (bytes == 0) return PsramBuffer(nullptr);
  return PsramBuffer(new (std::nothrow) uint8_t[bytes]);
}

HalMemory::HeapStats HalMemory::getDefaultHeap() {
  const MemInfo m = readMemInfo();
  return {m.available, m.total, m.available, m.available / 2};
}
HalMemory::HeapStats HalMemory::getInternalHeap() { return getDefaultHeap(); }
// The large-heap app: report the same pool as "PSRAM" so firmware features that
// need the extra RAM (vector fonts, full-page grayscale planes) stay enabled.
HalMemory::HeapStats HalMemory::getPsramHeap() { return getDefaultHeap(); }
