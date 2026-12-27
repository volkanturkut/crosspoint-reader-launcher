#pragma once

#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

class Print;

// Arduino's Printable interface: objects that can print themselves to a Print.
class Printable {
 public:
  virtual ~Printable() = default;
  virtual size_t printTo(Print& p) const = 0;
};

// Arduino Print with the subset of helpers used by the firmware.
class Print {
 public:
  virtual ~Print() = default;
  virtual size_t write(uint8_t c) = 0;
  virtual size_t write(const uint8_t* buffer, size_t size) {
    size_t n = 0;
    while (n < size && write(buffer[n]) == 1) n++;
    return n;
  }
  size_t write(const char* s) { return s ? write(reinterpret_cast<const uint8_t*>(s), std::strlen(s)) : 0; }
  size_t write(const char* s, size_t n) { return write(reinterpret_cast<const uint8_t*>(s), n); }

  size_t print(const char* s) { return s ? write(s) : 0; }
  size_t print(const std::string& s) { return write(s.c_str(), s.size()); }
  size_t print(char c) { return write(static_cast<uint8_t>(c)); }
  size_t print(int v) { return printDec(static_cast<long long>(v)); }
  size_t print(unsigned v) { return printDec(static_cast<unsigned long long>(v)); }
  size_t print(long v) { return printDec(static_cast<long long>(v)); }
  size_t print(unsigned long v) { return printDec(static_cast<unsigned long long>(v)); }
  size_t print(long long v) { return printDec(static_cast<long long>(v)); }
  size_t print(unsigned long long v) { return printDec(static_cast<unsigned long long>(v)); }
  size_t print(double v, int digits = 2) {
    char buf[48];
    int n = std::snprintf(buf, sizeof(buf), "%.*f", digits, v);
    return write(buf, static_cast<size_t>(n > 0 ? n : 0));
  }
  size_t print(const Printable& p) { return p.printTo(*this); }

  size_t println() { return write("\r\n"); }
  template <typename T>
  size_t println(const T& v) {
    size_t n = print(v);
    return n + println();
  }
  size_t println(const Printable& p) {
    size_t n = p.printTo(*this);
    return n + println();
  }

  size_t printf(const char* fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    int n = std::vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n <= 0) return 0;
    return write(buf, static_cast<size_t>(n < (int)sizeof(buf) ? n : (int)sizeof(buf) - 1));
  }

  virtual void flush() {}

 private:
  size_t printDec(long long v) {
    char buf[32];
    int n = std::snprintf(buf, sizeof(buf), "%lld", v);
    return write(buf, static_cast<size_t>(n > 0 ? n : 0));
  }
  size_t printDec(unsigned long long v) {
    char buf[32];
    int n = std::snprintf(buf, sizeof(buf), "%llu", v);
    return write(buf, static_cast<size_t>(n > 0 ? n : 0));
  }
};
