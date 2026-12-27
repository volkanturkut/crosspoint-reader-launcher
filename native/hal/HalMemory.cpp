#include <HalMemory.h>

#include <new>

void HalMemory::PsramDeleter::operator()(uint8_t* buffer) const { delete[] buffer; }

HalMemory::PsramBuffer HalMemory::allocatePsram(size_t bytes) {
  if (bytes == 0) return PsramBuffer(nullptr);
  return PsramBuffer(new (std::nothrow) uint8_t[bytes]);
}

HalMemory::HeapStats HalMemory::getDefaultHeap() {
  return {256u * 1024u * 1024u, 512u * 1024u * 1024u, 128u * 1024u * 1024u, 64u * 1024u * 1024u};
}
HalMemory::HeapStats HalMemory::getInternalHeap() { return getDefaultHeap(); }
HalMemory::HeapStats HalMemory::getPsramHeap() { return getDefaultHeap(); }
