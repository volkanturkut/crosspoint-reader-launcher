// Android stand-in for the ESP-IDF heap capability allocator: one plain heap.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdlib>

#define MALLOC_CAP_EXEC 1
#define MALLOC_CAP_32BIT 2
#define MALLOC_CAP_8BIT 4
#define MALLOC_CAP_DMA 8
#define MALLOC_CAP_SPIRAM 1024
#define MALLOC_CAP_INTERNAL 2048
#define MALLOC_CAP_DEFAULT 4096

inline void* heap_caps_malloc(size_t size, uint32_t) { return std::malloc(size ? size : 1); }
inline void* heap_caps_realloc(void* ptr, size_t size, uint32_t) { return std::realloc(ptr, size ? size : 1); }
inline void* heap_caps_calloc(size_t n, size_t size, uint32_t) { return std::calloc(n, size); }
inline void heap_caps_free(void* ptr) { std::free(ptr); }
inline size_t heap_caps_get_free_size(uint32_t) { return 128u * 1024u * 1024u; }
inline size_t heap_caps_get_largest_free_block(uint32_t caps) {
  // Report no PSRAM: firmware code then keeps allocations on the normal heap.
  return (caps & MALLOC_CAP_SPIRAM) ? 0 : 64u * 1024u * 1024u;
}
inline size_t heap_caps_get_total_size(uint32_t) { return 512u * 1024u * 1024u; }
