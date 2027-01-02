// Android implementation of the firmware's WiFiClass and Network.h.
//
// Every call that needs the radio is forwarded through JNI to
// app/src/main/java/com/crosspoint/reader/WifiBridge.java, which reads the
// phone's real Wi-Fi state from ConnectivityManager/WifiManager and joins
// networks through the system's WifiNetworkSpecifier prompt.
#include <Network.h>
#include <WiFi.h>
#include <esp_mac.h>
#include <android/log.h>
#include <jni.h>

#include <arpa/inet.h>
#include <netdb.h>
#include <sys/socket.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

WiFiClass WiFi;
NetworkClass Network;

namespace {
JavaVM* g_vm = nullptr;
}  // namespace

void setWifiBridgeVm(JavaVM* vm) { g_vm = vm; }

// JNI handles for WifiBridge.java (file scope: initialized by JNI_OnLoad).
static jclass g_wifiClass = nullptr;
static jmethodID g_getStatus = nullptr;
static jmethodID g_getSsid = nullptr;
static jmethodID g_getBssid = nullptr;
static jmethodID g_getRssi = nullptr;
static jmethodID g_getFrequency = nullptr;
static jmethodID g_getIp = nullptr;
static jmethodID g_getMac = nullptr;
static jmethodID g_begin = nullptr;
static jmethodID g_disconnect = nullptr;
static jmethodID g_requestScan = nullptr;
static jmethodID g_getScanState = nullptr;
static jmethodID g_getScanList = nullptr;
static jmethodID g_clearScan = nullptr;
static jmethodID g_startHotspot = nullptr;
static jmethodID g_stopHotspot = nullptr;
static jmethodID g_hotspotSsid = nullptr;
static jmethodID g_hotspotPass = nullptr;
static jmethodID g_hotspotAddress = nullptr;
static jmethodID g_setMulticast = nullptr;

// Must run on a Java thread that can see the app's class loader: called from
// JNI_OnLoad (which runs on the thread that loaded libcrosspoint.so). A plain
// FindClass() from the firmware thread attached with AttachCurrentThread would
// only search the boot classpath and miss WifiBridge.
void initWifiBridgeJni(JNIEnv* env) {
  if (!env || g_wifiClass) return;
  jclass local = env->FindClass("com/crosspoint/reader/WifiBridge");
  if (!local) {
    env->ExceptionClear();
    __android_log_print(ANDROID_LOG_WARN, "CrossPointWifi", "WifiBridge class not found");
    return;
  }
  g_wifiClass = static_cast<jclass>(env->NewGlobalRef(local));
  env->DeleteLocalRef(local);
  g_getStatus = env->GetStaticMethodID(g_wifiClass, "getStatus", "()I");
  g_getSsid = env->GetStaticMethodID(g_wifiClass, "getSsid", "()Ljava/lang/String;");
  g_getBssid = env->GetStaticMethodID(g_wifiClass, "getBssid", "()Ljava/lang/String;");
  g_getRssi = env->GetStaticMethodID(g_wifiClass, "getRssi", "()I");
  g_getFrequency = env->GetStaticMethodID(g_wifiClass, "getFrequency", "()I");
  g_getIp = env->GetStaticMethodID(g_wifiClass, "getIp", "()Ljava/lang/String;");
  g_getMac = env->GetStaticMethodID(g_wifiClass, "getMac", "()Ljava/lang/String;");
  g_begin = env->GetStaticMethodID(g_wifiClass, "begin", "(Ljava/lang/String;Ljava/lang/String;)Z");
  g_disconnect = env->GetStaticMethodID(g_wifiClass, "disconnect", "()V");
  g_requestScan = env->GetStaticMethodID(g_wifiClass, "requestScan", "()V");
  g_getScanState = env->GetStaticMethodID(g_wifiClass, "getScanState", "()I");
  g_getScanList = env->GetStaticMethodID(g_wifiClass, "getScanList", "()[Ljava/lang/String;");
  g_clearScan = env->GetStaticMethodID(g_wifiClass, "clearScan", "()V");
  g_startHotspot = env->GetStaticMethodID(g_wifiClass, "startHotspot", "()Z");
  g_stopHotspot = env->GetStaticMethodID(g_wifiClass, "stopHotspot", "()V");
  g_hotspotSsid = env->GetStaticMethodID(g_wifiClass, "hotspotSsid", "()Ljava/lang/String;");
  g_hotspotPass = env->GetStaticMethodID(g_wifiClass, "hotspotPassphrase", "()Ljava/lang/String;");
  g_hotspotAddress = env->GetStaticMethodID(g_wifiClass, "hotspotAddress", "()Ljava/lang/String;");
  g_setMulticast = env->GetStaticMethodID(g_wifiClass, "setMulticast", "(Z)V");
  if (env->ExceptionCheck()) {
    env->ExceptionClear();
    __android_log_print(ANDROID_LOG_WARN, "CrossPointWifi", "WifiBridge method lookup failed");
    env->DeleteGlobalRef(g_wifiClass);
    g_wifiClass = nullptr;
    return;
  }
  __android_log_print(ANDROID_LOG_INFO, "CrossPointWifi", "WifiBridge JNI ready");
}

namespace {

// Calls a static Java method on the calling thread; returns false when the
// bridge is not ready (e.g. before the Android activity initialized).
template <typename Fn>
bool withEnv(Fn&& fn) {
  if (!g_vm || !g_wifiClass) return false;
  JNIEnv* env = nullptr;
  bool detach = false;
  if (g_vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) != JNI_OK) {
    if (g_vm->AttachCurrentThread(&env, nullptr) != JNI_OK) return false;
    detach = true;
  }
  fn(env);
  if (env->ExceptionCheck()) env->ExceptionClear();
  if (detach) g_vm->DetachCurrentThread();
  return true;
}

int callInt(jmethodID mid, int fallback = 0) {
  int out = fallback;
  withEnv([&](JNIEnv* env) {
    if (mid) out = env->CallStaticIntMethod(g_wifiClass, mid);
  });
  return out;
}

std::string callString(jmethodID mid) {
  std::string out;
  withEnv([&](JNIEnv* env) {
    if (!mid) return;
    auto s = static_cast<jstring>(env->CallStaticObjectMethod(g_wifiClass, mid));
    if (!s) return;
    const char* utf = env->GetStringUTFChars(s, nullptr);
    if (utf) {
      out = utf;
      env->ReleaseStringUTFChars(s, utf);
    }
    env->DeleteLocalRef(s);
  });
  return out;
}

std::atomic<bool> g_beginRequested{false};

// Scan results, as last fetched from Java.
std::mutex g_scanMutex;
std::vector<WiFiClass::ScanEntry> g_scan;
int16_t g_scanCount = WIFI_SCAN_FAILED;
bool g_scanAsync = false;
uint8_t g_bssidBuf[6] = {};
uint8_t g_scanBssidBuf[6] = {};

bool parseBssid(const std::string& s, uint8_t out[6]) {
  unsigned v[6];
  if (std::sscanf(s.c_str(), "%x:%x:%x:%x:%x:%x", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) != 6) return false;
  for (int i = 0; i < 6; i++) out[i] = static_cast<uint8_t>(v[i]);
  return true;
}
}  // namespace

// ---------------------------------------------------------------- WiFiClass

wl_status_t WiFiClass::status() {
  if (mode_ == WIFI_MODE_NULL) return WL_DISCONNECTED;
  return static_cast<wl_status_t>(callInt(g_getStatus, WL_DISCONNECTED));
}

bool WiFiClass::mode(wifi_mode_t m) {
  mode_ = m;
  return true;
}

bool WiFiClass::begin(const char* ssid, const char* passphrase, int32_t, const uint8_t*, bool, int32_t) {
  if (!ssid) return false;
  mode_ = WIFI_MODE_STA;
  g_beginRequested = true;
  bool ok = false;
  withEnv([&](JNIEnv* env) {
    jstring jssid = env->NewStringUTF(ssid);
    jstring jpass = env->NewStringUTF(passphrase ? passphrase : "");
    ok = env->CallStaticBooleanMethod(g_wifiClass, g_begin, jssid, jpass) == JNI_TRUE;
    env->DeleteLocalRef(jssid);
    env->DeleteLocalRef(jpass);
  });
  if (!ok) __android_log_print(ANDROID_LOG_INFO, "CrossPointWifi", "begin(%s) -> pending/failed", ssid);
  return true;
}

bool WiFiClass::disconnect(bool, bool) {
  g_beginRequested = false;
  withEnv([&](JNIEnv* env) { env->CallStaticVoidMethod(g_wifiClass, g_disconnect); });
  return true;
}

IPAddress WiFiClass::localIP() {
  if (mode_ == WIFI_MODE_NULL) return IPAddress();
  return IPAddress(callString(g_getIp).c_str());
}

// ---------------------------------------------------------------- soft AP (Android local-only hotspot)

bool WiFiClass::softAP(const char*, const char*, int, int, int, bool) {
  mode_ = WIFI_MODE_AP;
  bool ok = false;
  withEnv([&](JNIEnv* env) { ok = env->CallStaticBooleanMethod(g_wifiClass, g_startHotspot) == JNI_TRUE; });
  __android_log_print(ok ? ANDROID_LOG_INFO : ANDROID_LOG_WARN, "CrossPointWifi", "softAP -> %s (ssid='%s')",
                      ok ? "started" : "failed", softAPSSID().c_str());
  return ok;
}

bool WiFiClass::softAPdisconnect(bool) {
  withEnv([&](JNIEnv* env) { env->CallStaticVoidMethod(g_wifiClass, g_stopHotspot); });
  if (mode_ == WIFI_MODE_AP) mode_ = WIFI_MODE_NULL;
  return true;
}

IPAddress WiFiClass::softAPIP() { return IPAddress(callString(g_hotspotAddress).c_str()); }
String WiFiClass::softAPSSID() { return String(callString(g_hotspotSsid)); }
String WiFiClass::softAPPassword() { return String(callString(g_hotspotPass)); }

void setWifiMulticast(bool on) {
  withEnv([&](JNIEnv* env) { env->CallStaticVoidMethod(g_wifiClass, g_setMulticast, on ? JNI_TRUE : JNI_FALSE); });
}

int WiFiClass::RSSI() { return callInt(g_getRssi, 0); }

String WiFiClass::SSID() { return String(callString(g_getSsid)); }

uint8_t* WiFiClass::BSSID() {
  std::memset(g_bssidBuf, 0, sizeof(g_bssidBuf));
  parseBssid(callString(g_getBssid), g_bssidBuf);
  return g_bssidBuf;
}

void WiFiClass::BSSID(uint8_t* out) {
  if (!out) return;
  std::memcpy(out, BSSID(), 6);
}

int32_t WiFiClass::channel() {
  const int freq = callInt(g_getFrequency, 0);
  if (freq == 2484) return 14;
  if (freq >= 2412 && freq < 2484) return (freq - 2407) / 5;
  if (freq >= 5000) return freq / 5 - 1000;
  return 0;
}

uint8_t WiFiClass::encryptionType() { return WIFI_AUTH_WPA2_PSK; }

String WiFiClass::macAddress() { return String(callString(g_getMac)); }

String WiFiClass::SSID(uint8_t i) {
  std::lock_guard<std::mutex> lock(g_scanMutex);
  return i < g_scan.size() ? String(g_scan[i].ssid) : String();
}

int32_t WiFiClass::RSSI(uint8_t i) {
  std::lock_guard<std::mutex> lock(g_scanMutex);
  return i < g_scan.size() ? g_scan[i].rssi : 0;
}

uint8_t* WiFiClass::BSSID(uint8_t i) {
  std::lock_guard<std::mutex> lock(g_scanMutex);
  std::memset(g_scanBssidBuf, 0, sizeof(g_scanBssidBuf));
  if (i < g_scan.size()) parseBssid(g_scan[i].bssid, g_scanBssidBuf);
  return g_scanBssidBuf;
}

int32_t WiFiClass::channel(uint8_t i) {
  std::lock_guard<std::mutex> lock(g_scanMutex);
  return i < g_scan.size() ? g_scan[i].channel : 0;
}

uint8_t WiFiClass::encryptionType(uint8_t i) {
  std::lock_guard<std::mutex> lock(g_scanMutex);
  return i < g_scan.size() ? g_scan[i].auth : WIFI_AUTH_OPEN;
}

int16_t WiFiClass::scanNetworks(bool async, bool, bool, uint32_t) {
  mode_ = WIFI_MODE_STA;
  g_scanAsync = async;
  {
    std::lock_guard<std::mutex> lock(g_scanMutex);
    g_scan.clear();
    g_scanCount = WIFI_SCAN_RUNNING;
  }
  withEnv([&](JNIEnv* env) { env->CallStaticVoidMethod(g_wifiClass, g_requestScan); });
  if (!async) {
    // Synchronously wait for the scan to complete (bounded).
    for (int i = 0; i < 100; i++) {
      const int16_t n = scanComplete();
      if (n != WIFI_SCAN_RUNNING) return n;
      delay(100);
    }
    return WIFI_SCAN_FAILED;
  }
  return WIFI_SCAN_RUNNING;
}

int16_t WiFiClass::scanComplete() {
  {
    std::lock_guard<std::mutex> lock(g_scanMutex);
    if (g_scanCount != WIFI_SCAN_RUNNING) return g_scanCount;
  }
  const int state = callInt(g_getScanState, WIFI_SCAN_FAILED);
  if (state == -1) return WIFI_SCAN_RUNNING;  // SCAN_RUNNING
  if (state < 0) return WIFI_SCAN_FAILED;
  std::vector<WiFiClass::ScanEntry> entries;
  withEnv([&](JNIEnv* env) {
    auto arr = static_cast<jobjectArray>(env->CallStaticObjectMethod(g_wifiClass, g_getScanList));
    if (!arr) return;
    const jsize n = env->GetArrayLength(arr);
    for (jsize i = 0; i < n; i++) {
      auto js = static_cast<jstring>(env->GetObjectArrayElement(arr, i));
      if (!js) continue;
      const char* utf = env->GetStringUTFChars(js, nullptr);
      if (utf) {
        // ssid \t bssid \t rssi \t channel \t auth
        char ssid[128] = {};
        char bssid[32] = {};
        int rssi = 0, ch = 0, auth = 0;
        if (std::sscanf(utf, "%127[^\t]\t%31[^\t]\t%d\t%d\t%d", ssid, bssid, &rssi, &ch, &auth) >= 3) {
          WiFiClass::ScanEntry e;
          e.ssid = ssid;
          e.bssid = bssid;
          e.rssi = rssi;
          e.channel = ch;
          e.auth = static_cast<uint8_t>(auth);
          entries.push_back(std::move(e));
        }
        env->ReleaseStringUTFChars(js, utf);
      }
      env->DeleteLocalRef(js);
    }
    env->DeleteLocalRef(arr);
  });
  std::lock_guard<std::mutex> lock(g_scanMutex);
  g_scan = std::move(entries);
  g_scanCount = static_cast<int16_t>(g_scan.size());
  return g_scanCount;
}

void WiFiClass::scanDelete() {
  withEnv([&](JNIEnv* env) { env->CallStaticVoidMethod(g_wifiClass, g_clearScan); });
  std::lock_guard<std::mutex> lock(g_scanMutex);
  g_scan.clear();
  g_scanCount = WIFI_SCAN_FAILED;
}

// The phone's real Wi-Fi MAC (the shim's esp_read_mac used to return a fake
// constant). WifiBridge.java reads it from NetworkInterface.getHardwareAddress();
// when Android does not expose it, keep a stable locally-administered value.
esp_err_t esp_read_mac(uint8_t* mac, int) {
  if (!mac) return ESP_FAIL;
  const String m = WiFi.macAddress();
  unsigned v[6] = {0};
  if (std::sscanf(m.c_str(), "%x:%x:%x:%x:%x:%x", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) == 6) {
    bool allZero = true;
    for (int i = 0; i < 6; i++) {
      mac[i] = static_cast<uint8_t>(v[i] & 0xFF);
      if (mac[i] != 0) allZero = false;
    }
    if (!allZero) return ESP_OK;
  }
  static const uint8_t kFallback[6] = {0x02, 0x43, 0x50, 0x41, 0x4E, 0x44};
  for (int i = 0; i < 6; i++) mac[i] = kFallback[i];
  return ESP_OK;
}

// ---------------------------------------------------------------- Network.h

int NetworkClass::hostByName(const char* host, IPAddress& out) {
  if (!host || !*host) return 0;
  struct addrinfo hints {};
  hints.ai_family = AF_INET;
  hints.ai_socktype = SOCK_STREAM;
  struct addrinfo* res = nullptr;
  if (getaddrinfo(host, nullptr, &hints, &res) != 0 || !res) return 0;
  auto* sa = reinterpret_cast<struct sockaddr_in*>(res->ai_addr);
  const uint32_t addr = ntohl(sa->sin_addr.s_addr);
  out = IPAddress(static_cast<uint8_t>(addr >> 24), static_cast<uint8_t>(addr >> 16),
                  static_cast<uint8_t>(addr >> 8), static_cast<uint8_t>(addr));
  freeaddrinfo(res);
  return 1;
}
