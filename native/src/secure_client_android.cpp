// Android implementation of the SDK's freeink::SecureClient (SecureNet).
//
// Upstream this is a wolfSSL TLS 1.3 client over a WiFiClient transport. On
// Android the TLS session is provided by the platform (javax.net.ssl SSLSocket
// via app/.../TlsBridge.java, reached through JNI): HttpDownloader,
// SecureHttpClient, OtaUpdater, the OPDS browser and KOReader sync all work
// unchanged on top of it. Supports setInsecure() (the firmware's default for
// these fetches) and a single PEM root via setCACert().
#include <Network.h>
#include <SecureClient.h>
#include <android/log.h>
#include <jni.h>

#include <cstdlib>
#include <cstring>
#include <string>

namespace {

JavaVM* g_vm = nullptr;
jclass g_tlsClass = nullptr;
jmethodID g_connect = nullptr;
jmethodID g_write = nullptr;
jmethodID g_read = nullptr;
jmethodID g_available = nullptr;
jmethodID g_peek = nullptr;
jmethodID g_close = nullptr;
jmethodID g_connected = nullptr;

struct TlsSession {
  int id = -1;
  std::string ca;  // backing storage for _rootCA handed to Java
};

template <typename Fn>
bool withTlsEnv(Fn&& fn) {
  if (!g_vm || !g_tlsClass) return false;
  JNIEnv* env = nullptr;
  bool detach = false;
  if (g_vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) != JNI_OK) {
    if (g_vm->AttachCurrentThread(&env, nullptr) != JNI_OK) return false;
    detach = true;
  }
  fn(env);
  if (env->ExceptionCheck()) {
    env->ExceptionDescribe();
    env->ExceptionClear();
  }
  if (detach) g_vm->DetachCurrentThread();
  return true;
}

int wrapCount(size_t n) { return n > 0x7FFFFFFF ? 0x7FFFFFFF : static_cast<int>(n); }
int wrapOff(size_t n) { return n > 0x7FFFFFFF ? 0x7FFFFFFF : static_cast<int>(n); }

TlsSession* sessionOf(void* ssl) { return static_cast<TlsSession*>(ssl); }

}  // namespace

void setTlsBridgeVm(JavaVM* vm) { g_vm = vm; }

// Runs on the thread that loaded libcrosspoint.so, so FindClass() sees the
// app's class loader.
void initTlsBridgeJni(JNIEnv* env) {
  if (!env || g_tlsClass) return;
  jclass local = env->FindClass("com/crosspoint/reader/TlsBridge");
  if (!local) {
    env->ExceptionClear();
    __android_log_print(ANDROID_LOG_WARN, "CrossPointTls", "TlsBridge class not found");
    return;
  }
  g_tlsClass = static_cast<jclass>(env->NewGlobalRef(local));
  env->DeleteLocalRef(local);
  g_connect = env->GetStaticMethodID(g_tlsClass, "connect", "(Ljava/lang/String;IZLjava/lang/String;I)I");
  g_write = env->GetStaticMethodID(g_tlsClass, "write", "(I[BII)I");
  g_read = env->GetStaticMethodID(g_tlsClass, "read", "(I[BII)I");
  g_available = env->GetStaticMethodID(g_tlsClass, "available", "(I)I");
  g_peek = env->GetStaticMethodID(g_tlsClass, "peek", "(I)I");
  g_close = env->GetStaticMethodID(g_tlsClass, "close", "(I)V");
  g_connected = env->GetStaticMethodID(g_tlsClass, "connected", "(I)Z");
  if (env->ExceptionCheck()) {
    env->ExceptionClear();
    __android_log_print(ANDROID_LOG_WARN, "CrossPointTls", "TlsBridge method lookup failed");
    env->DeleteGlobalRef(g_tlsClass);
    g_tlsClass = nullptr;
    return;
  }
  __android_log_print(ANDROID_LOG_INFO, "CrossPointTls", "TlsBridge JNI ready");
}

namespace freeink {

bool hostResolves(const char* host) {
  if (!host || !*host) return false;
  IPAddress ip;
  return Network.hostByName(host, ip) == 1;
}

SecureClient::~SecureClient() { stop(); }

void SecureClient::setCACert(const char* rootCA) {
  _rootCA = rootCA;
  _insecure = false;
}

void SecureClient::setInsecure() { _insecure = true; }

bool SecureClient::tls13Available() { return true; }

int SecureClient::connect(const char* host, uint16_t port) {
  if (!host || !*host) return 0;
  if (_shouldAbort && _shouldAbort()) {
    _aborted = true;
    return 0;
  }
  stop();
  _aborted = false;
  _tcpConnected = false;

  auto* session = new TlsSession();
  if (_rootCA) session->ca = _rootCA;
  int id = -1;
  bool called = withTlsEnv([&](JNIEnv* env) {
    jstring jhost = env->NewStringUTF(host);
    jstring jca = session->ca.empty() ? nullptr : env->NewStringUTF(session->ca.c_str());
    id = env->CallStaticIntMethod(g_tlsClass, g_connect, jhost, static_cast<jint>(port),
                                  _insecure ? JNI_TRUE : JNI_FALSE, jca, static_cast<jint>(_timeoutMs));
    env->DeleteLocalRef(jhost);
    if (jca) env->DeleteLocalRef(jca);
  });
  if (!called || id <= 0) {
    delete session;
    return 0;
  }
  session->id = id;
  _ssl = session;
  _connected = true;
  _tcpConnected = true;
  if (_shouldAbort && _shouldAbort()) _aborted = true;
  return 1;
}

int SecureClient::connect(IPAddress ip, uint16_t port) { return connect(ip.toString().c_str(), port); }

bool SecureClient::abortRequested() {
  if (_shouldAbort && _shouldAbort()) _aborted = true;
  return _aborted;
}

int SecureClient::connectWithMethod(const char* host, uint16_t port, void*, const char*) { return connect(host, port); }

size_t SecureClient::write(uint8_t b) { return write(&b, 1); }

size_t SecureClient::write(const uint8_t* buf, size_t size) {
  TlsSession* s = sessionOf(_ssl);
  if (!s || s->id < 0 || !buf || size == 0) return 0;
  size_t sent = 0;
  // Java byte[] copies are bounded per call; the firmware writes in modest chunks.
  while (sent < size) {
    const size_t chunk = std::min<size_t>(size - sent, 16384);
    int n = -1;
    withTlsEnv([&](JNIEnv* env) {
      jbyteArray arr = env->NewByteArray(wrapCount(chunk));
      if (!arr) return;
      env->SetByteArrayRegion(arr, 0, wrapCount(chunk), reinterpret_cast<const jbyte*>(buf + sent));
      n = env->CallStaticIntMethod(g_tlsClass, g_write, s->id, arr, 0, wrapCount(chunk));
      env->DeleteLocalRef(arr);
    });
    if (n <= 0) {
      _connected = false;
      break;
    }
    sent += static_cast<size_t>(n);
  }
  return sent;
}

int SecureClient::available() {
  TlsSession* s = sessionOf(_ssl);
  if (!s || s->id < 0) return 0;
  int n = 0;
  withTlsEnv([&](JNIEnv* env) { n = env->CallStaticIntMethod(g_tlsClass, g_available, s->id); });
  return n < 0 ? 0 : n;
}

int SecureClient::read() {
  uint8_t b = 0;
  const int n = read(&b, 1);
  return n == 1 ? b : -1;
}

int SecureClient::read(uint8_t* buf, size_t size) {
  TlsSession* s = sessionOf(_ssl);
  if (!s || s->id < 0 || !buf || size == 0) return -1;
  const size_t want = std::min<size_t>(size, 16384);
  int n = -1;
  withTlsEnv([&](JNIEnv* env) {
    jbyteArray arr = env->NewByteArray(wrapCount(want));
    if (!arr) return;
    n = env->CallStaticIntMethod(g_tlsClass, g_read, s->id, arr, 0, wrapCount(want));
    if (n > 0) env->GetByteArrayRegion(arr, 0, n, reinterpret_cast<jbyte*>(buf));
    env->DeleteLocalRef(arr);
  });
  if (n < 0) _connected = false;
  return n;
}

int SecureClient::peek() {
  TlsSession* s = sessionOf(_ssl);
  if (!s || s->id < 0) return -1;
  int n = -1;
  withTlsEnv([&](JNIEnv* env) { n = env->CallStaticIntMethod(g_tlsClass, g_peek, s->id); });
  return n;
}

void SecureClient::flush() {}

void SecureClient::stop() {
  TlsSession* s = sessionOf(_ssl);
  if (s) {
    if (s->id >= 0) {
      withTlsEnv([&](JNIEnv* env) { env->CallStaticVoidMethod(g_tlsClass, g_close, s->id); });
    }
    delete s;
    _ssl = nullptr;
  }
  _connected = false;
  _tcpConnected = false;
}

uint8_t SecureClient::connected() {
  TlsSession* s = sessionOf(_ssl);
  if (!_connected || !s || s->id < 0) return 0;
  jboolean ok = JNI_FALSE;
  withTlsEnv([&](JNIEnv* env) { ok = env->CallStaticBooleanMethod(g_tlsClass, g_connected, s->id); });
  if (ok != JNI_TRUE) {
    _connected = false;
    return 0;
  }
  return 1;
}

}  // namespace freeink
