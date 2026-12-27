// Minimal re-implementation of the Arduino String class on top of std::string,
// for hosting the CrossPoint reader firmware outside the Arduino runtime.
#pragma once

#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

class String {
 public:
  String() = default;
  String(const char* s) : s_(s ? s : "") {}
  String(const char* s, unsigned len) : s_(s ? s : "", s ? len : 0) {}
  // Explicit: real Arduino String has no implicit std::string conversion, and
  // keeping it explicit preserves overload resolution such as
  // FsHelpers::hasTxtExtension(std::string) -> std::string_view.
  explicit String(const std::string& s) : s_(s) {}
  String(const String&) = default;
  String(String&&) noexcept = default;
  explicit String(char c) : s_(1, c) {}
  explicit String(int v, unsigned char base = 10) : s_(fromInt(static_cast<long long>(v), base)) {}
  explicit String(unsigned v, unsigned char base = 10) : s_(fromInt(static_cast<long long>(v), base)) {}
  explicit String(long v, unsigned char base = 10) : s_(fromInt(static_cast<long long>(v), base)) {}
  explicit String(unsigned long v, unsigned char base = 10) : s_(fromInt(static_cast<long long>(v), base)) {}
  explicit String(long long v, unsigned char base = 10) : s_(fromInt(v, base)) {}
  explicit String(unsigned long long v, unsigned char base = 10)
      : s_(base == 10 ? std::to_string(v) : fromInt(static_cast<long long>(v), base)) {}
  explicit String(double v, unsigned char decimals = 2) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.*f", (int)decimals, v);
    s_ = buf;
  }

  String& operator=(const String&) = default;
  String& operator=(String&&) noexcept = default;
  String& operator=(const char* s) {
    s_ = s ? s : "";
    return *this;
  }

  // ---- queries
  const char* c_str() const { return s_.c_str(); }
  const std::string& str() const { return s_; }
  unsigned length() const { return static_cast<unsigned>(s_.size()); }
  unsigned size() const { return length(); }
  bool isEmpty() const { return s_.empty(); }
  char charAt(unsigned i) const { return i < s_.size() ? s_[i] : 0; }
  char operator[](unsigned i) const { return charAt(i); }
  char& operator[](unsigned i) { return s_[i]; }
  explicit operator bool() const { return !s_.empty(); }
  bool reserve(unsigned n) {
    s_.reserve(n);
    return true;
  }
  void clear() { s_.clear(); }

  // ---- concatenation
  String& operator+=(const String& o) {
    s_ += o.s_;
    return *this;
  }
  String& operator+=(const char* c) {
    if (c) s_ += c;
    return *this;
  }
  String& operator+=(char c) {
    s_ += c;
    return *this;
  }
  String& operator+=(int v) {
    s_ += fromInt(v, 10);
    return *this;
  }
  String& operator+=(unsigned v) {
    s_ += fromInt(v, 10);
    return *this;
  }
  String& operator+=(long v) {
    s_ += fromInt(v, 10);
    return *this;
  }
  String& operator+=(unsigned long v) {
    s_ += fromInt(static_cast<long long>(v), 10);
    return *this;
  }
  String& operator+=(double v) {
    s_ += String(v).s_;
    return *this;
  }
  // Arduino's concat() returns true on success; ArduinoJson's String writer relies on it.
  bool concat(const String& o) {
    *this += o;
    return true;
  }
  bool concat(const char* c) {
    *this += c;
    return true;
  }
  bool concat(const char* c, unsigned len) {
    if (!c) return false;
    s_.append(c, len);
    return true;
  }
  bool concat(char c, unsigned times) {
    for (unsigned i = 0; i < times; i++) s_.push_back(c);
    return true;
  }
  bool concat(char c) {
    *this += c;
    return true;
  }
  bool concat(int v) {
    *this += v;
    return true;
  }
  bool concat(unsigned v) {
    *this += v;
    return true;
  }
  bool concat(long v) {
    *this += v;
    return true;
  }
  bool concat(unsigned long v) {
    *this += v;
    return true;
  }
  bool concat(double v) {
    *this += v;
    return true;
  }

  // ---- comparison
  int compareTo(const String& o) const { return s_.compare(o.s_); }
  bool equals(const String& o) const { return s_ == o.s_; }
  bool equals(const char* c) const { return c && s_ == c; }
  bool equalsIgnoreCase(const String& o) const;
  bool operator==(const String& o) const { return s_ == o.s_; }
  bool operator==(const char* c) const { return c ? s_ == c : s_.empty(); }
  bool operator!=(const String& o) const { return s_ != o.s_; }
  bool operator!=(const char* c) const { return !(*this == c); }
  bool operator<(const String& o) const { return s_ < o.s_; }
  bool operator<=(const String& o) const { return s_ <= o.s_; }
  bool operator>(const String& o) const { return s_ > o.s_; }
  bool operator>=(const String& o) const { return s_ >= o.s_; }

  // ---- searching
  bool startsWith(const String& p) const { return s_.compare(0, p.s_.size(), p.s_) == 0; }
  bool startsWith(const char* p) const { return p && s_.compare(0, std::strlen(p), p) == 0; }
  bool endsWith(const String& p) const {
    return p.s_.size() <= s_.size() && s_.compare(s_.size() - p.s_.size(), p.s_.size(), p.s_) == 0;
  }
  bool endsWith(const char* p) const { return p && endsWith(String(p)); }
  int indexOf(char c, unsigned from = 0) const {
    size_t p = s_.find(c, from);
    return p == std::string::npos ? -1 : static_cast<int>(p);
  }
  int indexOf(const String& needle, unsigned from = 0) const {
    size_t p = s_.find(needle.s_, from);
    return p == std::string::npos ? -1 : static_cast<int>(p);
  }
  int indexOf(const char* needle, unsigned from = 0) const { return needle ? indexOf(String(needle), from) : -1; }
  int lastIndexOf(char c) const {
    size_t p = s_.rfind(c);
    return p == std::string::npos ? -1 : static_cast<int>(p);
  }
  int lastIndexOf(char c, unsigned from) const {
    size_t p = s_.rfind(c, from);
    return p == std::string::npos ? -1 : static_cast<int>(p);
  }
  int lastIndexOf(const String& needle) const {
    size_t p = s_.rfind(needle.s_);
    return p == std::string::npos ? -1 : static_cast<int>(p);
  }

  // ---- transforms (in place, Arduino semantics)
  void toLowerCase() {
    for (auto& c : s_) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  }
  void toUpperCase() {
    for (auto& c : s_) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
  }
  void trim() {
    size_t b = 0, e = s_.size();
    while (b < e && std::isspace(static_cast<unsigned char>(s_[b]))) b++;
    while (e > b && std::isspace(static_cast<unsigned char>(s_[e - 1]))) e--;
    s_ = s_.substr(b, e - b);
  }
  void replace(char find, char repl) {
    for (auto& c : s_)
      if (c == find) c = repl;
  }
  void replace(const String& find, const String& repl) {
    if (find.s_.empty()) return;
    size_t pos = 0;
    while ((pos = s_.find(find.s_, pos)) != std::string::npos) {
      s_.replace(pos, find.s_.size(), repl.s_);
      pos += repl.s_.size();
    }
  }
  void remove(unsigned index) {
    if (index < s_.size()) s_.erase(index);
  }
  void remove(unsigned index, unsigned count) {
    if (index < s_.size()) s_.erase(index, count);
  }
  void setCharAt(unsigned i, char c) {
    if (i < s_.size()) s_[i] = c;
  }
  void toCharArray(char* buf, unsigned bufsize, unsigned index = 0) const {
    if (!buf || bufsize == 0) return;
    size_t n = index < s_.size() ? std::min<size_t>(bufsize - 1, s_.size() - index) : 0;
    if (n) std::memcpy(buf, s_.data() + index, n);
    buf[n] = 0;
  }

  // Range-based for over String: for (char c : str).
  char* begin() { return s_.empty() ? &dummy_ : &s_[0]; }
  char* end() { return s_.empty() ? &dummy_ : &s_[0] + s_.size(); }
  const char* begin() const { return s_.data(); }
  const char* end() const { return s_.data() + s_.size(); }

  // ---- extraction
  String substring(unsigned begin) const { return begin >= s_.size() ? String() : String(s_.substr(begin)); }
  String substring(unsigned begin, unsigned end) const {
    if (begin > end) std::swap(begin, end);
    if (begin >= s_.size()) return String();
    return String(s_.substr(begin, end - begin));
  }
  long toInt() const { return std::atol(s_.c_str()); }
  float toFloat() const { return static_cast<float>(std::atof(s_.c_str())); }
  double toDouble() const { return std::atof(s_.c_str()); }

  friend String operator+(const String& a, const String& b) {
    String r(a);
    r += b;
    return r;
  }
  friend String operator+(const String& a, const char* b) {
    String r(a);
    r += b;
    return r;
  }
  friend String operator+(const char* a, const String& b) {
    String r(a);
    r += b;
    return r;
  }
  friend String operator+(const String& a, char b) {
    String r(a);
    r += b;
    return r;
  }
  friend String operator+(const String& a, int b) {
    String r(a);
    r += b;
    return r;
  }
  friend String operator+(const String& a, unsigned b) {
    String r(a);
    r += b;
    return r;
  }

 private:
  static std::string fromInt(long long v, unsigned char base) {
    if (base == 16) {
      char buf[32];
      std::snprintf(buf, sizeof(buf), "%llx", static_cast<unsigned long long>(v));
      return buf;
    }
    if (base == 8) {
      char buf[32];
      std::snprintf(buf, sizeof(buf), "%llo", static_cast<unsigned long long>(v));
      return buf;
    }
    if (base == 2) {
      unsigned long long u = static_cast<unsigned long long>(v);
      std::string out;
      do {
        out.insert(out.begin(), static_cast<char>('0' + (u & 1)));
        u >>= 1;
      } while (u);
      return out;
    }
    return std::to_string(v);
  }

  std::string s_;
  char dummy_ = 0;
};

inline bool String::equalsIgnoreCase(const String& o) const {
  if (s_.size() != o.s_.size()) return false;
  for (size_t i = 0; i < s_.size(); i++)
    if (std::tolower(static_cast<unsigned char>(s_[i])) != std::tolower(static_cast<unsigned char>(o.s_[i])))
      return false;
  return true;
}
