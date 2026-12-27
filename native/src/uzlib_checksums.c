/* Checksum helpers that the full uzlib library normally provides alongside
 * tinflate.c. The CrossPoint tree only vendors tinflate.c. */
#include <stddef.h>
#include <stdint.h>

uint32_t uzlib_adler32(const void* data, unsigned int length, uint32_t state) {
  const uint8_t* p = (const uint8_t*)data;
  uint32_t a = state & 0xFFFFu;
  uint32_t b = (state >> 16) & 0xFFFFu;
  if (a == 0 || a == 1) a = 1;
  while (length > 0) {
    unsigned int chunk = length > 5552 ? 5552 : length;
    length -= chunk;
    while (chunk--) {
      a += *p++;
      b += a;
    }
    a %= 65521u;
    b %= 65521u;
  }
  return (b << 16) | a;
}

uint32_t uzlib_crc32(const void* data, unsigned int length, uint32_t state) {
  static uint32_t table[256];
  static int ready = 0;
  if (!ready) {
    for (uint32_t i = 0; i < 256; i++) {
      uint32_t c = i;
      for (int k = 0; k < 8; k++) c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
      table[i] = c;
    }
    ready = 1;
  }
  const uint8_t* p = (const uint8_t*)data;
  uint32_t crc = ~state;
  while (length--) crc = table[(crc ^ *p++) & 0xFFu] ^ (crc >> 8);
  return ~crc;
}
