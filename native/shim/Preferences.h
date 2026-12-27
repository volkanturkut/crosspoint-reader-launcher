// Android stand-in for the Arduino-ESP32 NVS Preferences store. Values live in
// an in-process map keyed by "namespace/key".
#pragma once

#include <WString.h>

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <string>

class Preferences {
 public:
  bool begin(const char* name, bool readOnly = false) {
    name_ = name ? name : "";
    readOnly_ = readOnly;
    return true;
  }
  void end() {}
  bool clear() {
    std::lock_guard<std::mutex> lock(mutex());
    const std::string prefix = name_ + "/";
    for (auto it = store().begin(); it != store().end();) {
      if (it->first.rfind(prefix, 0) == 0)
        it = store().erase(it);
      else
        ++it;
    }
    return true;
  }
  bool remove(const char* key) {
    std::lock_guard<std::mutex> lock(mutex());
    return store().erase(name_ + "/" + (key ? key : "")) != 0;
  }
  bool isKey(const char* key) {
    std::string v;
    return getRaw(key, v);
  }

  size_t putString(const char* key, const String& value) {
    set(key, value.str());
    return value.length();
  }
  size_t putString(const char* key, const char* value) {
    set(key, value ? value : "");
    return value ? std::strlen(value) : 0;
  }
  String getString(const char* key, const String& def = String()) {
    std::string v;
    return getRaw(key, v) ? String(v) : def;
  }
  size_t putLong64(const char* key, int64_t value) {
    set(key, std::to_string(value));
    return 8;
  }
  int64_t getLong64(const char* key, int64_t def = 0) {
    std::string v;
    return getRaw(key, v) ? std::strtoll(v.c_str(), nullptr, 10) : def;
  }
  size_t putULong64(const char* key, uint64_t value) {
    set(key, std::to_string(value));
    return 8;
  }
  uint64_t getULong64(const char* key, uint64_t def = 0) {
    std::string v;
    return getRaw(key, v) ? std::strtoull(v.c_str(), nullptr, 10) : def;
  }
  size_t putLong(const char* key, int32_t value) {
    set(key, std::to_string(value));
    return 4;
  }
  int32_t getLong(const char* key, int32_t def = 0) {
    std::string v;
    return getRaw(key, v) ? static_cast<int32_t>(std::strtol(v.c_str(), nullptr, 10)) : def;
  }
  size_t putULong(const char* key, uint32_t value) {
    set(key, std::to_string(value));
    return 4;
  }
  uint32_t getULong(const char* key, uint32_t def = 0) {
    std::string v;
    return getRaw(key, v) ? static_cast<uint32_t>(std::strtoul(v.c_str(), nullptr, 10)) : def;
  }
  size_t putInt(const char* key, int32_t value) { return putLong(key, value); }
  int32_t getInt(const char* key, int32_t def = 0) { return getLong(key, def); }
  size_t putUInt(const char* key, uint32_t value) { return putULong(key, value); }
  uint32_t getUInt(const char* key, uint32_t def = 0) { return getULong(key, def); }
  size_t putShort(const char* key, int16_t value) { return putLong(key, value); }
  int16_t getShort(const char* key, int16_t def = 0) { return static_cast<int16_t>(getLong(key, def)); }
  size_t putUShort(const char* key, uint16_t value) { return putULong(key, value); }
  uint16_t getUShort(const char* key, uint16_t def = 0) { return static_cast<uint16_t>(getULong(key, def)); }
  size_t putChar(const char* key, int8_t value) { return putLong(key, value); }
  int8_t getChar(const char* key, int8_t def = 0) { return static_cast<int8_t>(getLong(key, def)); }
  size_t putUChar(const char* key, uint8_t value) { return putULong(key, value); }
  uint8_t getUChar(const char* key, uint8_t def = 0) { return static_cast<uint8_t>(getULong(key, def)); }
  size_t putBool(const char* key, bool value) { return putULong(key, value ? 1 : 0); }
  bool getBool(const char* key, bool def = false) {
    std::string v;
    return getRaw(key, v) ? (std::strtoul(v.c_str(), nullptr, 10) != 0) : def;
  }
  size_t putFloat(const char* key, float value) {
    set(key, std::to_string(value));
    return 4;
  }
  float getFloat(const char* key, float def = NAN) {
    std::string v;
    return getRaw(key, v) ? std::strtof(v.c_str(), nullptr) : def;
  }
  size_t putDouble(const char* key, double value) {
    set(key, std::to_string(value));
    return 8;
  }
  double getDouble(const char* key, double def = NAN) {
    std::string v;
    return getRaw(key, v) ? std::strtod(v.c_str(), nullptr) : def;
  }
  size_t putBytes(const char* key, const void* value, size_t len) {
    set(key, std::string(static_cast<const char*>(value), len));
    return len;
  }
  size_t getBytesLength(const char* key) {
    std::string v;
    return getRaw(key, v) ? v.size() : 0;
  }
  size_t getBytes(const char* key, void* buf, size_t maxLen) {
    std::string v;
    if (!getRaw(key, v)) return 0;
    const size_t n = v.size() < maxLen ? v.size() : maxLen;
    std::memcpy(buf, v.data(), n);
    return n;
  }

 private:
  static std::map<std::string, std::string>& store() {
    static std::map<std::string, std::string> s;
    return s;
  }
  static std::mutex& mutex() {
    static std::mutex m;
    return m;
  }
  void set(const char* key, const std::string& value) {
    if (readOnly_) return;
    std::lock_guard<std::mutex> lock(mutex());
    store()[name_ + "/" + (key ? key : "")] = value;
  }
  bool getRaw(const char* key, std::string& out) {
    std::lock_guard<std::mutex> lock(mutex());
    auto it = store().find(name_ + "/" + (key ? key : ""));
    if (it == store().end()) return false;
    out = it->second;
    return true;
  }

  std::string name_;
  bool readOnly_ = false;
};
