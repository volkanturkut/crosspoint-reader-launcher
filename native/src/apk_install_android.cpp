// Android back end for the APK self-update (ApkInstallBridge.java).
#include <ApkInstall.h>
#include <android/log.h>
#include <jni.h>

#include <cstring>
#include <vector>

namespace apk_update {

namespace {
JavaVM* g_apkVm = nullptr;
jclass g_apkClass = nullptr;
jmethodID g_beginSink = nullptr;
jmethodID g_writeChunk = nullptr;
jmethodID g_finishAndInstall = nullptr;
jmethodID g_abort = nullptr;
jmethodID g_pickFromStorage = nullptr;

constexpr size_t kFlushBytes = 64 * 1024;
std::vector<uint8_t> g_buffer;

template <typename Fn>
bool withEnv(Fn&& fn) {
  if (!g_apkVm || !g_apkClass) return false;
  JNIEnv* env = nullptr;
  bool detach = false;
  const jint st = g_apkVm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6);
  if (st == JNI_EDETACHED) {
    if (g_apkVm->AttachCurrentThread(&env, nullptr) != JNI_OK) return false;
    detach = true;
  } else if (st != JNI_OK || !env) {
    return false;
  }
  const bool ok = fn(env);
  if (env->ExceptionCheck()) env->ExceptionClear();
  if (detach) g_apkVm->DetachCurrentThread();
  return ok;
}

bool flushBuffer(JNIEnv* env) {
  if (g_buffer.empty()) return true;
  jbyteArray arr = env->NewByteArray(static_cast<jsize>(g_buffer.size()));
  if (!arr) return false;
  env->SetByteArrayRegion(arr, 0, static_cast<jsize>(g_buffer.size()),
                          reinterpret_cast<const jbyte*>(g_buffer.data()));
  const bool ok = env->CallStaticBooleanMethod(g_apkClass, g_writeChunk, arr) == JNI_TRUE;
  env->DeleteLocalRef(arr);
  g_buffer.clear();
  return ok;
}
}  // namespace

void setApkBridgeVm(void* vm) { g_apkVm = static_cast<JavaVM*>(vm); }

void initApkBridgeJni(void* envPtr) {
  JNIEnv* env = static_cast<JNIEnv*>(envPtr);
  if (!env || g_apkClass) return;
  jclass local = env->FindClass("com/crosspoint/reader/ApkInstallBridge");
  if (!local) {
    env->ExceptionClear();
    __android_log_print(ANDROID_LOG_WARN, "CrossPointApk", "ApkInstallBridge class not found");
    return;
  }
  g_apkClass = static_cast<jclass>(env->NewGlobalRef(local));
  env->DeleteLocalRef(local);
  g_beginSink = env->GetStaticMethodID(g_apkClass, "beginSink", "()Z");
  g_writeChunk = env->GetStaticMethodID(g_apkClass, "writeChunk", "([B)Z");
  g_finishAndInstall = env->GetStaticMethodID(g_apkClass, "finishAndInstall", "()Z");
  g_abort = env->GetStaticMethodID(g_apkClass, "abort", "()V");
  g_pickFromStorage = env->GetStaticMethodID(g_apkClass, "pickFromStorage", "()V");
  if (env->ExceptionCheck()) {
    env->ExceptionClear();
    g_apkClass = nullptr;
    __android_log_print(ANDROID_LOG_WARN, "CrossPointApk", "ApkInstallBridge methods not found");
  }
}

bool sinkBegin() {
  g_buffer.clear();
  return withEnv([](JNIEnv* env) { return env->CallStaticBooleanMethod(g_apkClass, g_beginSink) == JNI_TRUE; });
}

bool sinkWrite(const uint8_t* data, size_t len) {
  if (!data || len == 0) return true;
  g_buffer.insert(g_buffer.end(), data, data + len);
  if (g_buffer.size() < kFlushBytes) return true;
  return withEnv([&](JNIEnv* env) { return flushBuffer(env); });
}

bool sinkFinishAndInstall() {
  const bool flushed =
      withEnv([&](JNIEnv* env) { return flushBuffer(env); });
  if (!flushed) {
    sinkAbort();
    return false;
  }
  return withEnv([](JNIEnv* env) { return env->CallStaticBooleanMethod(g_apkClass, g_finishAndInstall) == JNI_TRUE; });
}

void sinkAbort() {
  g_buffer.clear();
  withEnv([](JNIEnv* env) {
    env->CallStaticVoidMethod(g_apkClass, g_abort);
    return true;
  });
}

void pickFromStorage() {
  withEnv([](JNIEnv* env) {
    env->CallStaticVoidMethod(g_apkClass, g_pickFromStorage);
    return true;
  });
}

}  // namespace apk_update
