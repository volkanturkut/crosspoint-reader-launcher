// Hashing/random primitives for the Android WolfsslCrypto shim (see
// shim/WolfsslCrypto.h). No RSA/AES: DRM-protected books are not supported.
#include <WolfsslCrypto.h>
#include <mbedtls/sha256.h>

#include <cstdint>
#include <cstdio>
#include <cstring>

namespace freeink {
namespace content {

namespace {

void sha1Block(uint32_t h[5], const uint8_t block[64]) {
  auto rol = [](uint32_t x, int n) { return (x << n) | (x >> (32 - n)); };
  uint32_t w[80];
  for (int i = 0; i < 16; i++)
    w[i] = (uint32_t(block[i * 4]) << 24) | (uint32_t(block[i * 4 + 1]) << 16) | (uint32_t(block[i * 4 + 2]) << 8) |
           block[i * 4 + 3];
  for (int i = 16; i < 80; i++) w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
  uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
  for (int i = 0; i < 80; i++) {
    uint32_t f, k;
    if (i < 20) {
      f = (b & c) | (~b & d);
      k = 0x5A827999;
    } else if (i < 40) {
      f = b ^ c ^ d;
      k = 0x6ED9EBA1;
    } else if (i < 60) {
      f = (b & c) | (b & d) | (c & d);
      k = 0x8F1BBCDC;
    } else {
      f = b ^ c ^ d;
      k = 0xCA62C1D6;
    }
    const uint32_t t = rol(a, 5) + f + e + k + w[i];
    e = d;
    d = c;
    c = rol(b, 30);
    b = a;
    a = t;
  }
  h[0] += a;
  h[1] += b;
  h[2] += c;
  h[3] += d;
  h[4] += e;
}

}  // namespace

void WolfsslCrypto::sha1(const uint8_t* data, size_t len, uint8_t out[20]) {
  uint32_t h[5] = {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0};
  uint8_t block[64];
  size_t i = 0;
  for (; i + 64 <= len; i += 64) sha1Block(h, data + i);
  const size_t rem = len - i;
  std::memcpy(block, data + i, rem);
  block[rem] = 0x80;
  if (rem < 56) {
    std::memset(block + rem + 1, 0, 56 - rem - 1);
  } else {
    std::memset(block + rem + 1, 0, 64 - rem - 1);
    sha1Block(h, block);
    std::memset(block, 0, 56);
  }
  const uint64_t bits = static_cast<uint64_t>(len) * 8;
  for (int j = 0; j < 8; j++) block[56 + j] = static_cast<uint8_t>(bits >> (56 - 8 * j));
  sha1Block(h, block);
  for (int j = 0; j < 5; j++) {
    out[j * 4] = static_cast<uint8_t>(h[j] >> 24);
    out[j * 4 + 1] = static_cast<uint8_t>(h[j] >> 16);
    out[j * 4 + 2] = static_cast<uint8_t>(h[j] >> 8);
    out[j * 4 + 3] = static_cast<uint8_t>(h[j]);
  }
}

void WolfsslCrypto::sha256(const uint8_t* data, size_t len, uint8_t out[32]) {
  mbedtls_sha256(data, len, out, 0);
}

void WolfsslCrypto::randomBytes(uint8_t* out, size_t len) {
  FILE* f = std::fopen("/dev/urandom", "rb");
  if (f) {
    const size_t got = std::fread(out, 1, len, f);
    std::fclose(f);
    if (got == len) return;
  }
  // Fallback: xorshift seeded from the clock (never expected to be reached).
  static uint64_t state = 0x9E3779B97F4A7C15ull;
  for (size_t i = 0; i < len; i++) {
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    out[i] = static_cast<uint8_t>(state);
  }
}

}  // namespace content
}  // namespace freeink
