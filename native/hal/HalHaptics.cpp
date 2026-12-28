#include "HalHaptics.h"

#include <android/log.h>
#include <jni.h>

namespace {
JavaVM* g_hapticVm = nullptr;
jclass g_hapticClass = nullptr;
jmethodID g_hapticPulse = nullptr;
jmethodID g_hapticLongPress = nullptr;

void callBool(const jmethodID method, const jint amplitude) {
  if (!g_hapticVm || !g_hapticClass || !method) return;
  JNIEnv* env = nullptr;
  bool detach = false;
  const jint st = g_hapticVm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6);
  if (st == JNI_EDETACHED) {
    if (g_hapticVm->AttachCurrentThread(&env, nullptr) != JNI_OK) return;
    detach = true;
  } else if (st != JNI_OK) {
    return;
  }
  env->CallStaticVoidMethod(g_hapticClass, method, amplitude);
  if (env->ExceptionCheck()) env->ExceptionClear();
  if (detach) g_hapticVm->DetachCurrentThread();
}

void callPulse(const jint ms, const jint amplitude) {
  if (!g_hapticVm || !g_hapticClass || !g_hapticPulse) return;
  JNIEnv* env = nullptr;
  bool detach = false;
  const jint st = g_hapticVm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6);
  if (st == JNI_EDETACHED) {
    if (g_hapticVm->AttachCurrentThread(&env, nullptr) != JNI_OK) return;
    detach = true;
  } else if (st != JNI_OK) {
    return;
  }
  env->CallStaticVoidMethod(g_hapticClass, g_hapticPulse, ms, amplitude);
  if (env->ExceptionCheck()) env->ExceptionClear();
  if (detach) g_hapticVm->DetachCurrentThread();
}
}  // namespace

void setHapticBridgeVm(void* vm) { g_hapticVm = static_cast<JavaVM*>(vm); }

void initHapticBridgeJni(void* envPtr) {
  JNIEnv* env = static_cast<JNIEnv*>(envPtr);
  if (!env || g_hapticClass) return;
  jclass local = env->FindClass("com/crosspoint/reader/HapticBridge");
  if (!local) {
    env->ExceptionClear();
    __android_log_print(ANDROID_LOG_WARN, "CrossPointHaptic", "HapticBridge class not found");
    return;
  }
  g_hapticClass = static_cast<jclass>(env->NewGlobalRef(local));
  env->DeleteLocalRef(local);
  g_hapticPulse = env->GetStaticMethodID(g_hapticClass, "pulse", "(II)V");
  g_hapticLongPress = env->GetStaticMethodID(g_hapticClass, "longPress", "(I)V");
  if (env->ExceptionCheck()) {
    env->ExceptionClear();
    g_hapticClass = nullptr;
  }
}

void HalHaptics::longPress(const bool enabled, const uint8_t intensity) {
  if (!enabled) return;
  callBool(g_hapticLongPress, intensity >= 2 ? 220 : 150);
}

void HalHaptics::feedback(const bool enabled, const bool pressed, const uint8_t intensity) {
  if (!enabled || !pressed) return;
  callPulse(intensity == 0 ? 8 : (intensity == 1 ? 12 : 16), intensity == 0 ? 90 : (intensity == 1 ? 140 : 200));
}
