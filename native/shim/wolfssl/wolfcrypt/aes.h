#pragma once
// wolfSSL AES API used by the firmware's /api/crypto endpoint. AES is not
// available in the Android port (no wolfSSL): the primitives report failure,
// which the endpoint turns into an error field.
#include <cstddef>
#include <cstdint>

#ifndef WOLFSSL_BYTE_TYPES_DEFINED
#define WOLFSSL_BYTE_TYPES_DEFINED
typedef unsigned char byte;
typedef uint32_t word32;
#endif

#ifndef AES_ENCRYPTION
#define AES_ENCRYPTION 0
#define AES_DECRYPTION 1
#endif

struct Aes {
  int devId = 0;
  void* heap = nullptr;
  int keylen = 0;
  void* buf = nullptr;
};

inline int wc_AesInit(Aes* aes, void* heap, int) {
  if (aes) {
    aes->heap = heap;
    aes->buf = nullptr;
  }
  return 0;
}
inline void wc_AesFree(Aes*) {}
inline int wc_AesSetKey(Aes*, const byte*, word32, const byte*, int) { return -1; }
inline int wc_AesCbcEncrypt(Aes*, byte*, const byte*, word32) { return -1; }
inline int wc_AesCbcDecrypt(Aes*, byte*, const byte*, word32) { return -1; }
