#include "HalFrontlight.h"

#include <Logging.h>
#include <android/log.h>
#include <jni.h>

HalFrontlight HalFrontlight::instance;

namespace {
JavaVM* g_lightVm = nullptr;
jclass g_lightClass = nullptr;
jmethodID g_lightSetState = nullptr;
bool g_lightInitFailed = false;

bool pushToJava(const bool on, const uint8_t brightness, const uint8_t warmth) {
  if (!g_lightVm || !g_lightClass) return false;
  JNIEnv* env = nullptr;
  bool detach = false;
  const jint st = g_lightVm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6);
  if (st == JNI_EDETACHED) {
    if (g_lightVm->AttachCurrentThread(&env, nullptr) != JNI_OK) return false;
    detach = true;
  } else if (st != JNI_OK || !env) {
    return false;
  }
  env->CallStaticVoidMethod(g_lightClass, g_lightSetState, on ? JNI_TRUE : JNI_FALSE, static_cast<jint>(brightness),
                            static_cast<jint>(warmth));
  if (env->ExceptionCheck()) env->ExceptionClear();
  if (detach) g_lightVm->DetachCurrentThread();
  return true;
}
}  // namespace

void setBrightnessBridgeVm(void* vm) { g_lightVm = static_cast<JavaVM*>(vm); }

void initBrightnessBridgeJni(void* envPtr) {
  JNIEnv* env = static_cast<JNIEnv*>(envPtr);
  if (!env || g_lightClass) return;
  jclass local = env->FindClass("com/crosspoint/reader/BrightnessBridge");
  if (!local) {
    env->ExceptionClear();
    g_lightInitFailed = true;
    __android_log_print(ANDROID_LOG_WARN, "CrossPointLight", "BrightnessBridge class not found");
    return;
  }
  g_lightClass = static_cast<jclass>(env->NewGlobalRef(local));
  env->DeleteLocalRef(local);
  g_lightSetState = env->GetStaticMethodID(g_lightClass, "setState", "(ZII)V");
  if (env->ExceptionCheck()) {
    env->ExceptionClear();
    g_lightClass = nullptr;
    g_lightInitFailed = true;
    __android_log_print(ANDROID_LOG_WARN, "CrossPointLight", "BrightnessBridge.setState not found");
  }
}

void HalFrontlight::push() {
  pushedOnce = true;
  pushedOn = lit;
  pushedBrightness = lastBrightness;
  pushedWarmth = lastWarmth;
  pushToJava(lit, lastBrightness, lastWarmth);
}

void HalFrontlight::begin(const uint8_t brightness, const uint8_t warmth, const bool on) {
  lastBrightness = brightness > 100 ? 100 : brightness;
  lastWarmth = warmth > 100 ? 100 : warmth;
  lit = on;
  LOG_INF("LIGHT", "Frontlight up: %u%% warm=%u%% %s", lastBrightness, lastWarmth, lit ? "on" : "off");
  push();
}

void HalFrontlight::setBrightness(const uint8_t percent) {
  lastBrightness = percent > 100 ? 100 : percent;
  if (lit) push();
}

void HalFrontlight::setWarmth(const uint8_t warmPercent) {
  lastWarmth = warmPercent > 100 ? 100 : warmPercent;
  push();
}

void HalFrontlight::setOn(const bool on) {
  if (on == lit) return;
  lit = on;
  push();
}

void HalFrontlight::sync() {
  if (!pushedOnce || pushedOn != lit || pushedBrightness != lastBrightness || pushedWarmth != lastWarmth) push();
}
