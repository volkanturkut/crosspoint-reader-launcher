// Real base64 helper implementing the Arduino base64 API the firmware expects
// (ObfuscationUtils, LCP helpers).
#pragma once

#include <WString.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>

struct base64 {
  static String encode(const uint8_t* data, size_t len) {
    static const char* tbl = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((len + 2) / 3) * 4);
    for (size_t i = 0; i < len; i += 3) {
      const uint32_t b0 = data[i];
      const uint32_t b1 = i + 1 < len ? data[i + 1] : 0;
      const uint32_t b2 = i + 2 < len ? data[i + 2] : 0;
      const uint32_t triple = (b0 << 16) | (b1 << 8) | b2;
      out.push_back(tbl[(triple >> 18) & 0x3F]);
      out.push_back(tbl[(triple >> 12) & 0x3F]);
      out.push_back(i + 1 < len ? tbl[(triple >> 6) & 0x3F] : '=');
      out.push_back(i + 2 < len ? tbl[triple & 0x3F] : '=');
    }
    return String(out);
  }
  static String encode(const char* s) {
    return s ? encode(reinterpret_cast<const uint8_t*>(s), std::strlen(s)) : String();
  }
  static String encode(const String& s) {
    return encode(reinterpret_cast<const uint8_t*>(s.c_str()), s.length());
  }

  static String decode(const String& in) {
    const std::string s = in.str();
    auto val = [](char c) -> int {
      if (c >= 'A' && c <= 'Z') return c - 'A';
      if (c >= 'a' && c <= 'z') return c - 'a' + 26;
      if (c >= '0' && c <= '9') return c - '0' + 52;
      if (c == '+') return 62;
      if (c == '/') return 63;
      return -1;
    };
    std::string out;
    uint32_t buf = 0;
    int bits = 0;
    for (char c : s) {
      const int v = val(c);
      if (v < 0) continue;  // skips '=' padding and whitespace
      buf = (buf << 6) | static_cast<uint32_t>(v);
      bits += 6;
      if (bits >= 8) {
        bits -= 8;
        out.push_back(static_cast<char>((buf >> bits) & 0xFF));
      }
    }
    return String(out);
  }
};
