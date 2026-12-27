#pragma once
// Android host stand-in for the SDK MemoryManager. A phone has hundreds of MB
// of RAM, so there is no PSRAM pool to defend: sinks are recorded but never
// evicted for pressure, ensureFree() always succeeds and freeBytes() reports a
// large constant.
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace freeink {

enum class MemPool : uint8_t { Internal, Psram, Default };
enum class MemPressure : uint8_t { None, Soft, Hard };

struct CacheSink {
  const char* name = nullptr;
  uint8_t priority = 128;
  std::function<size_t(size_t bytesRequested)> evict;
};

class MemoryManager {
 public:
  static MemoryManager& instance() {
    static MemoryManager inst;
    return inst;
  }

  int registerSink(const CacheSink& sink) {
    sinks_.push_back(sink);
    return static_cast<int>(sinks_.size());
  }
  void unregisterSink(int) {}
  void unregisterSink(const char*) {}

  bool ensureFree(size_t, MemPool = MemPool::Default) { return true; }
  size_t freeBytes(MemPool = MemPool::Default) const { return 256u * 1024u * 1024u; }
  size_t largestFreeBlock(MemPool = MemPool::Default) const { return 64u * 1024u * 1024u; }
  size_t minEverFree(MemPool = MemPool::Default) const { return 128u * 1024u * 1024u; }

  size_t clearCaches(size_t bytesTarget = 0) {
    size_t freed = 0;
    std::vector<CacheSink> ordered = sinks_;
    for (auto it = ordered.rbegin(); it != ordered.rend(); ++it) {
      if (!it->evict) continue;
      const size_t want = bytesTarget > freed ? bytesTarget - freed : 0;
      freed += it->evict(want);
    }
    return freed;
  }
  size_t boost(size_t* freeBefore = nullptr, size_t* freeAfter = nullptr, MemPool = MemPool::Default) {
    const size_t before = freeBytes();
    const size_t freed = clearCaches(0);
    if (freeBefore) *freeBefore = before;
    if (freeAfter) *freeAfter = freeBytes();
    return freed;
  }
  [[noreturn]] void rebootBoost() { __builtin_trap(); }
  void setWatermarks(uint8_t = 60, uint8_t = 75) {}
  size_t relievePressure() { return 0; }
  void releaseTaskStack(const char*) {}
  void arenaReset(int) {}
  void arenaDestroy(int) {}
  size_t arenaRemaining(int) const { return 0; }

 private:
  MemoryManager() = default;
  std::vector<CacheSink> sinks_;
};

}  // namespace freeink
