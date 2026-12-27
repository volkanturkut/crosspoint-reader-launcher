// Compile-time stand-in for the Arduino-ESP32 MD5Builder (used by plugin
// hashing in the web API).
#pragma once

#include <Arduino.h>

#include <cstdint>
#include <string>

class MD5Builder {
 public:
  void begin() { data_.clear(); }
  void add(const uint8_t* data, size_t len) { data_.append(reinterpret_cast<const char*>(data), len); }
  void add(const char* s) {
    if (s) data_ += s;
  }
  void add(const String& s) { data_ += s.str(); }
  void add(uint8_t v) { data_.push_back(static_cast<char>(v)); }
  void calculate() {
    // Deterministic 16-byte digest placeholder (FNV-1a based); not cryptographic.
    uint64_t h = 1469598103934665603ull;
    for (unsigned char c : data_) {
      h ^= c;
      h *= 1099511628211ull;
    }
    for (int i = 0; i < 16; i++) {
      digest_[i] = static_cast<uint8_t>(h >> ((i % 8) * 8));
      if (i == 7) h = h * 6364136223846793005ull + 1442695040888963407ull;
    }
  }
  String toString() {
    static const char* hex = "0123456789abcdef";
    String out;
    for (int i = 0; i < 16; i++) {
      out += hex[digest_[i] >> 4];
      out += hex[digest_[i] & 0xF];
    }
    return out;
  }
  void getBytes(uint8_t* out) {
    for (int i = 0; i < 16; i++) out[i] = digest_[i];
  }

 private:
  std::string data_;
  uint8_t digest_[16] = {};
};
