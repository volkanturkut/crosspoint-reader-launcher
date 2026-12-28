// RadioPort for Android: the BLE page turner (lib/BlePageTurner) on top of the
// phone's Bluetooth LE stack through BleBridge.java (BluetoothLeScanner /
// BluetoothGatt, HID-over-GATT client). Replaces NoRadio.cpp / SdkRadio.cpp.
//
// Incoming HID report frames (queued by Java) are decoded here into the two
// event kinds the runtime consumes:
//   RawEdge  - one button edge: which byte of which report changed (used to
//              learn per-remote button bindings);
//   KeyPress - a HID usage (keyboard page 0x07 usage id, or consumer page 0x0C
//              low byte) plus modifiers, on the press edge.
#include <Arduino.h>
#include <android/log.h>
#include <jni.h>

#include <atomic>
#include <cstdint>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "RadioPort.h"

#define BLELOG(...) __android_log_print(ANDROID_LOG_DEBUG, "CrossPointBle", __VA_ARGS__)
#define BLELOGW(...) __android_log_print(ANDROID_LOG_WARN, "CrossPointBle", __VA_ARGS__)

namespace bleturner::port {

namespace {
JavaVM* g_bleVm = nullptr;
jclass g_bleClass = nullptr;
jmethodID g_available = nullptr;
jmethodID g_begin = nullptr;
jmethodID g_end = nullptr;
jmethodID g_isRunning = nullptr;
jmethodID g_isScanning = nullptr;
jmethodID g_isConnected = nullptr;
jmethodID g_isConnecting = nullptr;
jmethodID g_linkedAddr = nullptr;
jmethodID g_linkedName = nullptr;
jmethodID g_takeFailure = nullptr;
jmethodID g_startScan = nullptr;
jmethodID g_stopScan = nullptr;
jmethodID g_foundCount = nullptr;
jmethodID g_foundAddr = nullptr;
jmethodID g_foundName = nullptr;
jmethodID g_bondCount = nullptr;
jmethodID g_bondAddr = nullptr;
jmethodID g_bondName = nullptr;
jmethodID g_armReconnect = nullptr;
jmethodID g_connect = nullptr;
jmethodID g_disconnect = nullptr;
jmethodID g_forget = nullptr;
jmethodID g_pollReport = nullptr;

Memo memo{0};

std::mutex g_mutex;
std::deque<RawEdge> g_raw;
std::deque<KeyPress> g_keys;
std::map<int, std::vector<uint8_t>> g_prevFrame;   // last frame per report id (key-diff base)
std::map<int, uint16_t> g_prevUsage;               // last consumer usage per report id
std::string g_addrBuf, g_nameBuf;
std::string g_failBuf;

template <typename Fn>
bool withEnv(Fn&& fn) {
  if (!g_bleVm || !g_bleClass) return false;
  JNIEnv* env = nullptr;
  bool detach = false;
  const jint st = g_bleVm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6);
  if (st == JNI_EDETACHED) {
    if (g_bleVm->AttachCurrentThread(&env, nullptr) != JNI_OK) return false;
    detach = true;
  } else if (st != JNI_OK || !env) {
    return false;
  }
  const bool ok = fn(env);
  if (env->ExceptionCheck()) env->ExceptionClear();
  if (detach) g_bleVm->DetachCurrentThread();
  return ok;
}

bool callBool(jmethodID mid) {
  bool r = false;
  withEnv([&](JNIEnv* env) {
    r = env->CallStaticBooleanMethod(g_bleClass, mid) == JNI_TRUE;
    return true;
  });
  return r;
}

int callInt(jmethodID mid) {
  jint r = 0;
  withEnv([&](JNIEnv* env) {
    r = env->CallStaticIntMethod(g_bleClass, mid);
    return true;
  });
  return static_cast<int>(r);
}

// Calls a String-returning method and stores the result in `out` (stable storage).
bool callString(jmethodID mid, std::string& out) {
  out.clear();
  bool ok = false;
  withEnv([&](JNIEnv* env) {
    jstring s = static_cast<jstring>(env->CallStaticObjectMethod(g_bleClass, mid));
    if (s) {
      const char* u = env->GetStringUTFChars(s, nullptr);
      if (u) {
        out = u;
        env->ReleaseStringUTFChars(s, u);
      }
      env->DeleteLocalRef(s);
      ok = true;
    }
    return true;
  });
  return ok;
}

bool callStringArg(jmethodID mid, const char* arg, std::string* out = nullptr) {
  bool ok = false;
  withEnv([&](JNIEnv* env) {
    jstring a = env->NewStringUTF(arg ? arg : "");
    if (!a) return false;
    if (out) {
      jstring s = static_cast<jstring>(env->CallStaticObjectMethod(g_bleClass, mid, a));
      if (s) {
        const char* u = env->GetStringUTFChars(s, nullptr);
        if (u) {
          *out = u;
          env->ReleaseStringUTFChars(s, u);
        }
        env->DeleteLocalRef(s);
        ok = true;
      }
    } else {
      ok = env->CallStaticBooleanMethod(g_bleClass, mid, a) == JNI_TRUE;
    }
    env->DeleteLocalRef(a);
    return ok;
  });
  return ok;
}

bool callIndexOfString(jmethodID mid, int index, std::string& out) {
  out.clear();
  bool ok = false;
  withEnv([&](JNIEnv* env) {
    jstring s = static_cast<jstring>(env->CallStaticObjectMethod(g_bleClass, mid, static_cast<jint>(index)));
    if (s) {
      const char* u = env->GetStringUTFChars(s, nullptr);
      if (u) {
        out = u;
        env->ReleaseStringUTFChars(s, u);
      }
      env->DeleteLocalRef(s);
      ok = true;
    }
    return true;
  });
  return ok;
}

void pushRaw(const RawEdge& e) {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (g_raw.size() < 64) g_raw.push_back(e);
}

void pushKey(const KeyPress& k) {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (g_keys.size() < 64) g_keys.push_back(k);
}

// Decodes one HID report frame: [reportId, page, len, values...].
//   page 1 (keyboard, HID keyboard page 0x07): values = [mods, reserved, usage1..usage6]
//   page 2 (consumer, page 0x0C):              values = 16-bit usage, little-endian
void ingestFrame(const uint8_t* e, const int total) {
  if (total < 3) return;
  const int reportId = e[0];
  const int page = e[1];
  const int len = e[2];
  if (3 + len > total || len <= 0) return;
  const uint8_t* v = e + 3;
  const uint32_t atMs = nowMs();

  std::lock_guard<std::mutex> lock(g_mutex);
  std::vector<uint8_t>& prev = g_prevFrame[reportId];
  const bool hadPrev = !prev.empty();
  if (static_cast<int>(prev.size()) != len) prev.assign(len, 0);

  if (page == 2) {
    // Consumer control: 16-bit usage little-endian (may be padded with zero bytes).
    const uint16_t usage = len >= 2 ? static_cast<uint16_t>(v[0] | (v[1] << 8)) : v[0];
    const uint16_t before = g_prevUsage.count(reportId) ? g_prevUsage[reportId] : 0;
    if (usage != before) {
      g_prevUsage[reportId] = usage;
      // Raw edge: first byte that changed (the binding identity on consumer reports).
      for (int i = 0; i < len; ++i) {
        if (prev[i] != v[i]) {
          RawEdge edge;
          edge.reportId = static_cast<uint8_t>(reportId);
          edge.byteIndex = static_cast<uint8_t>(i);
          edge.value = v[i];
          edge.pressed = usage != 0;
          edge.keycode = static_cast<uint8_t>(usage & 0xFF);
          edge.mods = 0;
          edge.atMs = atMs;
          if (g_raw.size() < 64) g_raw.push_back(edge);
          break;
        }
      }
      if (usage != 0) {
        KeyPress k;
        k.keycode = static_cast<uint8_t>(usage & 0xFF);  // VolumeUp 0xE9 / VolumeDown 0xEA / ScanNext 0xB5...
        k.mods = 0;
        k.pressed = true;
        if (g_keys.size() < 64) g_keys.push_back(k);
        BLELOG("consumer usage 0x%02X", usage & 0xFF);
      }
    }
    std::memcpy(prev.data(), v, len);
    return;
  }

  // Keyboard report: byte 0 = modifiers, byte 1 = reserved, bytes 2.. = HID usage ids.
  const uint8_t mods = v[0];
  const int firstKey = len >= 8 ? 2 : (len >= 2 ? 1 : 0);
  std::vector<uint8_t> nowKeys;
  for (int i = firstKey; i < len; ++i) {
    if (v[i] != 0) nowKeys.push_back(v[i]);
  }
  std::vector<uint8_t> prevKeys;
  for (int i = firstKey; i < len; ++i) {
    if (prev[i] != 0) prevKeys.push_back(prev[i]);
  }
  // Press edges: usages present now but not in the previous frame.
  uint8_t firstNew = 0;
  for (uint8_t k : nowKeys) {
    bool was = false;
    for (uint8_t p : prevKeys) was = was || p == k;
    if (!was) {
      if (firstNew == 0) firstNew = k;
      KeyPress kp;
      kp.keycode = k;
      kp.mods = mods;
      kp.pressed = true;
      if (g_keys.size() < 64) g_keys.push_back(kp);
      BLELOG("key usage 0x%02X mods 0x%02X", k, mods);
    }
  }
  // Raw edges: bytes that changed since the last frame.
  for (int i = 0; i < len; ++i) {
    if (prev[i] != v[i]) {
      RawEdge edge;
      edge.reportId = static_cast<uint8_t>(reportId);
      edge.byteIndex = static_cast<uint8_t>(i);
      edge.value = v[i];
      edge.pressed = v[i] != 0;
      edge.keycode = (i >= firstKey) ? v[i] : firstNew;
      edge.mods = mods;
      edge.wasRest = !hadPrev;
      edge.atMs = atMs;
      if (g_raw.size() < 64) g_raw.push_back(edge);
    }
  }
  std::memcpy(prev.data(), v, len);
}

Peer makePeer(std::string& addr, std::string& name) { return Peer{addr.c_str(), name.c_str()}; }
}  // namespace

void setBleBridgeVm(JavaVM* vm) { g_bleVm = vm; }

void initBleBridgeJni(JNIEnv* env) {
  if (!env || g_bleClass) return;
  jclass local = env->FindClass("com/crosspoint/reader/BleBridge");
  if (!local) {
    env->ExceptionClear();
    BLELOGW("BleBridge class not found");
    return;
  }
  g_bleClass = static_cast<jclass>(env->NewGlobalRef(local));
  env->DeleteLocalRef(local);
  g_available = env->GetStaticMethodID(g_bleClass, "available", "()Z");
  g_begin = env->GetStaticMethodID(g_bleClass, "begin", "()Z");
  g_end = env->GetStaticMethodID(g_bleClass, "end", "()V");
  g_isRunning = env->GetStaticMethodID(g_bleClass, "isRunning", "()Z");
  g_isScanning = env->GetStaticMethodID(g_bleClass, "isScanning", "()Z");
  g_isConnected = env->GetStaticMethodID(g_bleClass, "isConnected", "()Z");
  g_isConnecting = env->GetStaticMethodID(g_bleClass, "isConnecting", "()Z");
  g_linkedAddr = env->GetStaticMethodID(g_bleClass, "linkedAddr", "()Ljava/lang/String;");
  g_linkedName = env->GetStaticMethodID(g_bleClass, "linkedName", "()Ljava/lang/String;");
  g_takeFailure = env->GetStaticMethodID(g_bleClass, "takeFailure", "()Ljava/lang/String;");
  g_startScan = env->GetStaticMethodID(g_bleClass, "startScan", "(I)V");
  g_stopScan = env->GetStaticMethodID(g_bleClass, "stopScan", "()V");
  g_foundCount = env->GetStaticMethodID(g_bleClass, "foundCount", "()I");
  g_foundAddr = env->GetStaticMethodID(g_bleClass, "foundAddr", "(I)Ljava/lang/String;");
  g_foundName = env->GetStaticMethodID(g_bleClass, "foundName", "(I)Ljava/lang/String;");
  g_bondCount = env->GetStaticMethodID(g_bleClass, "bondCount", "()I");
  g_bondAddr = env->GetStaticMethodID(g_bleClass, "bondAddr", "(I)Ljava/lang/String;");
  g_bondName = env->GetStaticMethodID(g_bleClass, "bondName", "(I)Ljava/lang/String;");
  g_armReconnect = env->GetStaticMethodID(g_bleClass, "armReconnect", "(Ljava/lang/String;)Z");
  g_connect = env->GetStaticMethodID(g_bleClass, "connect", "(Ljava/lang/String;)Z");
  g_disconnect = env->GetStaticMethodID(g_bleClass, "disconnect", "()V");
  g_forget = env->GetStaticMethodID(g_bleClass, "forget", "(Ljava/lang/String;)V");
  g_pollReport = env->GetStaticMethodID(g_bleClass, "pollReport", "()[B");
  if (env->ExceptionCheck()) {
    env->ExceptionClear();
    g_bleClass = nullptr;
    BLELOGW("BleBridge methods not found");
  }
}

bool compiledIn() { return g_bleClass != nullptr; }

bool begin() {
  if (g_bleClass == nullptr) return false;
  const bool ok = callBool(g_begin);
  BLELOG("begin -> %s", ok ? "ok" : "failed");
  return ok;
}

bool end(uint32_t) {
  if (g_bleClass == nullptr) return true;
  withEnv([](JNIEnv* env) {
    env->CallStaticVoidMethod(g_bleClass, g_end);
    return true;
  });
  return true;
}

bool running() { return g_bleClass != nullptr && callBool(g_isRunning); }
bool stopping() { return false; }
bool connected() { return g_bleClass != nullptr && callBool(g_isConnected); }
bool connecting() { return g_bleClass != nullptr && callBool(g_isConnecting); }
ConnectionActivity connectionActivity() { return {connecting(), 0}; }
bool scanning() { return g_bleClass != nullptr && callBool(g_isScanning); }

// Pulls report frames from Java and decodes them into RawEdge / KeyPress.
void poll() {
  if (g_bleClass == nullptr) return;
  for (int guard = 0; guard < 16; ++guard) {
    uint8_t frame[80];
    int got = 0;
    withEnv([&](JNIEnv* env) {
      jbyteArray a = static_cast<jbyteArray>(env->CallStaticObjectMethod(g_bleClass, g_pollReport));
      if (a) {
        const jsize n = env->GetArrayLength(a);
        if (n > 0 && n <= static_cast<jsize>(sizeof(frame))) {
          env->GetByteArrayRegion(a, 0, n, reinterpret_cast<jbyte*>(frame));
          got = n;
        }
        env->DeleteLocalRef(a);
      }
      return true;
    });
    if (got <= 0) break;
    ingestFrame(frame, got);
  }
}

bool popRaw(RawEdge& out) {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (g_raw.empty()) return false;
  out = g_raw.front();
  g_raw.pop_front();
  return true;
}

bool popKey(KeyPress& out) {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (g_keys.empty()) return false;
  out = g_keys.front();
  g_keys.pop_front();
  return true;
}

bool armBondedReconnect(uint8_t, const char* priorityAddr) {
  if (g_bleClass == nullptr || priorityAddr == nullptr || priorityAddr[0] == '\0') return false;
  return callStringArg(g_armReconnect, priorityAddr);
}

Peer linked() {
  if (g_bleClass == nullptr) return Peer{"", ""};
  callString(g_linkedAddr, g_addrBuf);
  callString(g_linkedName, g_nameBuf);
  return makePeer(g_addrBuf, g_nameBuf);
}

void scan(const uint32_t durationMs) {
  if (g_bleClass == nullptr) return;
  withEnv([&](JNIEnv* env) {
    if (durationMs == 0)
      env->CallStaticVoidMethod(g_bleClass, g_stopScan);
    else
      env->CallStaticVoidMethod(g_bleClass, g_startScan, static_cast<jint>(durationMs));
    return true;
  });
}

bool connect(const char* addr) {
  if (g_bleClass == nullptr || addr == nullptr) return false;
  return callStringArg(g_connect, addr);
}

void disconnect() {
  if (g_bleClass == nullptr) return;
  withEnv([](JNIEnv* env) {
    env->CallStaticVoidMethod(g_bleClass, g_disconnect);
    return true;
  });
}

void forget(const char* addr) {
  if (g_bleClass == nullptr || addr == nullptr) return;
  withEnv([&](JNIEnv* env) {
    jstring a = env->NewStringUTF(addr);
    env->CallStaticVoidMethod(g_bleClass, g_forget, a);
    env->DeleteLocalRef(a);
    return true;
  });
}

bool takeConnectFailure(char* out, size_t outLen) {
  if (g_bleClass == nullptr || out == nullptr || outLen == 0) return false;
  if (!callString(g_takeFailure, g_failBuf) || g_failBuf.empty()) return false;
  std::snprintf(out, outLen, "%s", g_failBuf.c_str());
  g_failBuf.clear();
  return true;
}

uint8_t bondCount() { return g_bleClass == nullptr ? 0 : static_cast<uint8_t>(callInt(g_bondCount)); }

Peer bond(uint8_t index) {
  if (g_bleClass == nullptr) return Peer{"", ""};
  callIndexOfString(g_bondAddr, index, g_addrBuf);
  callIndexOfString(g_bondName, index, g_nameBuf);
  return makePeer(g_addrBuf, g_nameBuf);
}

uint8_t foundCount() { return g_bleClass == nullptr ? 0 : static_cast<uint8_t>(callInt(g_foundCount)); }

Peer found(uint8_t index) {
  if (g_bleClass == nullptr) return Peer{"", ""};
  callIndexOfString(g_foundAddr, index, g_addrBuf);
  callIndexOfString(g_foundName, index, g_nameBuf);
  return makePeer(g_addrBuf, g_nameBuf);
}

bool spawnStart() {
  std::thread([] { detail::startTask(); }).detach();
  return true;
}

uint32_t nowMs() { return static_cast<uint32_t>(millis()); }
void sleepMs(uint32_t ms) { delay(ms); }

Memo& restartMemo() { return memo; }

}  // namespace bleturner::port
