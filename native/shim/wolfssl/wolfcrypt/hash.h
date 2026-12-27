#pragma once
// wolfSSL hash one-shots used directly by the firmware's plugin API, provided
// here with the self-contained SHA implementation from the Android port.
#include <mbedtls/sha256.h>

#include <cstdint>

#ifndef WOLFSSL_BYTE_TYPES_DEFINED
#define WOLFSSL_BYTE_TYPES_DEFINED
typedef unsigned char byte;
typedef uint32_t word32;
#endif

inline int wc_Sha256Hash(const byte* data, word32 len, byte* hash) {
  return mbedtls_sha256(reinterpret_cast<const unsigned char*>(data), len, reinterpret_cast<unsigned char*>(hash), 0);
}
