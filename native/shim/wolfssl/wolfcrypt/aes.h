#pragma once
// Minimal wolfSSL AES-GCM subset used by the firmware's BookKey.cpp (the
// per-book wrapped content-key file), implemented on Android's JCA through
// native/src/content_crypto_android.cpp (androidAesGcm). Plain C++ so the
// firmware source compiles unchanged.
#include <cstddef>
#include <cstdint>
#include <cstring>

#ifndef INVALID_DEVID
#define INVALID_DEVID (-2)
#endif
#ifndef AES_ENCRYPTION
#define AES_ENCRYPTION 1
#define AES_DECRYPTION 0
#endif

typedef struct Aes {
  uint8_t key[32];
  uint8_t iv[16];
  int keyLen;
  int dir;
  int ready;
} Aes;

namespace freeink {
namespace content {
bool androidAesGcm(bool encrypt, const uint8_t key[32], const uint8_t iv[12], const uint8_t* aad, size_t aadLen,
                   const uint8_t* in, size_t inLen, uint8_t* out, size_t outLen);
int androidAesCbc(bool encrypt, const uint8_t* key, int keyLen, const uint8_t iv[16], const uint8_t* in,
                  size_t len, uint8_t* out);
}
}  // namespace freeink

// AES-CBC (no padding) for the web server's plugin crypto API.
inline int wc_AesSetKey(Aes* aes, const uint8_t* key, uint32_t len, const uint8_t* iv, int dir) {
  if (!aes || !key || !iv || (len != 16 && len != 32)) return -1;
  std::memcpy(aes->key, key, len);
  std::memcpy(aes->iv, iv, 16);
  aes->keyLen = static_cast<int>(len);
  aes->dir = dir;
  aes->ready = 1;
  return 0;
}

inline int wc_AesCbcEncrypt(Aes* aes, uint8_t* out, const uint8_t* in, uint32_t len) {
  if (!aes || !aes->ready) return -1;
  return freeink::content::androidAesCbc(true, aes->key, aes->keyLen, aes->iv, in, len, out) >= 0 ? 0 : -1;
}

inline int wc_AesCbcDecrypt(Aes* aes, uint8_t* out, const uint8_t* in, uint32_t len) {
  if (!aes || !aes->ready) return -1;
  return freeink::content::androidAesCbc(false, aes->key, aes->keyLen, aes->iv, in, len, out) >= 0 ? 0 : -1;
}

inline int wc_AesInit(Aes* aes, void*, int) {
  if (!aes) return -1;
  std::memset(aes, 0, sizeof(*aes));
  aes->ready = 1;
  return 0;
}

inline void wc_AesFree(Aes* aes) {
  if (aes) aes->ready = 0;
}

inline int wc_AesGcmSetKey(Aes* aes, const uint8_t* key, const uint32_t len) {
  if (!aes || !key || (len != 16 && len != 32)) return -1;
  std::memcpy(aes->key, key, len);
  aes->keyLen = static_cast<int>(len);
  return 0;
}

// out = ciphertext || tag(16)
inline int wc_AesGcmEncrypt(Aes* aes, uint8_t* out, const uint8_t* in, uint32_t inLen, const uint8_t* iv,
                            uint32_t ivLen, uint8_t* tag, uint32_t tagLen, const uint8_t* aad, uint32_t aadLen) {
  if (!aes || !aes->ready || ivLen != 12 || tagLen != 16) return -1;
  uint8_t tmp[256 + 16];
  if (inLen > 256) return -1;
  if (!freeink::content::androidAesGcm(true, aes->key, iv, aad, aadLen, in, inLen, tmp, inLen + 16)) return -1;
  std::memcpy(out, tmp, inLen);
  std::memcpy(tag, tmp + inLen, 16);
  return 0;
}

inline int wc_AesGcmDecrypt(Aes* aes, uint8_t* out, const uint8_t* in, uint32_t inLen, const uint8_t* iv,
                            uint32_t ivLen, const uint8_t* tag, uint32_t tagLen, const uint8_t* aad, uint32_t aadLen) {
  if (!aes || !aes->ready || ivLen != 12 || tagLen != 16) return -1;
  uint8_t tmp[256 + 16];
  if (inLen > 256) return -1;
  std::memcpy(tmp, in, inLen);
  std::memcpy(tmp + inLen, tag, 16);
  return freeink::content::androidAesGcm(false, aes->key, iv, aad, aadLen, tmp, inLen + 16, out, inLen) ? 0 : -1;
}
