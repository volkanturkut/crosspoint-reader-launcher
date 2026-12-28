#pragma once
// Minimal wolfSSL hash subset (wc_Sha256Hash) for BookKey.cpp, on top of
// native/src/content_crypto_android.cpp (JCA SHA-256).
#include <cstddef>
#include <cstdint>

namespace freeink {
namespace content {
void androidSha256(const uint8_t* data, size_t len, uint8_t out[32]);
}
}  // namespace freeink

inline int wc_Sha256Hash(const uint8_t* data, size_t len, uint8_t* out) {
  if (!out) return -1;
  freeink::content::androidSha256(data, len, out);
  return 0;
}
