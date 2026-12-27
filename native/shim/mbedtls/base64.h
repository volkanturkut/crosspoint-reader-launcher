// Android stand-in for mbedTLS' base64 codec (used by the firmware's
// PersistableStore obfuscation helper).
#pragma once

#include <cstddef>

#define MBEDTLS_ERR_BASE64_BUFFER_TOO_SMALL -0x002A
#define MBEDTLS_ERR_BASE64_INVALID_CHARACTER -0x002C

inline int mbedtls_base64_decode(unsigned char* dst, size_t dlen, size_t* olen, const unsigned char* src,
                                 size_t slen) {
  auto val = [](unsigned char c) -> int {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
  };
  size_t outLen = 0;
  int bits = 0;
  for (size_t i = 0; i < slen; i++) {
    const unsigned char c = src[i];
    if (c == '=' || c == '\r' || c == '\n') continue;
    if (val(c) < 0) return MBEDTLS_ERR_BASE64_INVALID_CHARACTER;
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      outLen++;
    }
  }
  if (olen) *olen = outLen;
  if (dst == nullptr || dlen < outLen) return MBEDTLS_ERR_BASE64_BUFFER_TOO_SMALL;
  outLen = 0;
  int acc = 0;
  bits = 0;
  for (size_t i = 0; i < slen; i++) {
    const unsigned char c = src[i];
    if (c == '=' || c == '\r' || c == '\n') continue;
    acc = (acc << 6) | val(c);
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      dst[outLen++] = static_cast<unsigned char>((acc >> bits) & 0xFF);
    }
  }
  if (olen) *olen = outLen;
  return 0;
}

inline int mbedtls_base64_encode(unsigned char* dst, size_t dlen, size_t* olen, const unsigned char* src, size_t slen) {
  static const char* tbl = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  const size_t need = ((slen + 2) / 3) * 4;
  if (olen) *olen = need;
  if (dst == nullptr || dlen < need) return MBEDTLS_ERR_BASE64_BUFFER_TOO_SMALL;
  size_t o = 0;
  for (size_t i = 0; i < slen; i += 3) {
    const unsigned b0 = src[i];
    const unsigned b1 = i + 1 < slen ? src[i + 1] : 0;
    const unsigned b2 = i + 2 < slen ? src[i + 2] : 0;
    const unsigned triple = (b0 << 16) | (b1 << 8) | b2;
    dst[o++] = static_cast<unsigned char>(tbl[(triple >> 18) & 0x3F]);
    dst[o++] = static_cast<unsigned char>(tbl[(triple >> 12) & 0x3F]);
    dst[o++] = static_cast<unsigned char>(i + 1 < slen ? tbl[(triple >> 6) & 0x3F] : '=');
    dst[o++] = static_cast<unsigned char>(i + 2 < slen ? tbl[triple & 0x3F] : '=');
  }
  if (olen) *olen = o;
  return 0;
}
