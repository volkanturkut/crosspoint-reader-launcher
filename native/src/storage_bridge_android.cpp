// Android bridge for the public storage folder (StorageBridge.java):
// Settings -> System -> Storage Folder opens Android's "All files access" page so
// the firmware can use /sdcard/CrossPoint (visible over USB/MTP).
#include <StorageBridgeNative.h>
#include <android/log.h>
#include <jni.h>

namespace storage_bridge {

namespace {
JavaVM* g_storageVm = nullptr;
jclass g_storageClass = nullptr;
jmethodID g_openAllFiles = nullptr;
}  // namespace

void setStorageBridgeVm(void* vm) { g_storageVm = static_cast<JavaVM*>(vm); }

void initStorageBridgeJni(void* envPtr) {
  JNIEnv* env = static_cast<JNIEnv*>(envPtr);
  if (!env || g_storageClass) return;
  jclass local = env->FindClass("com/crosspoint/reader/StorageBridge");
  if (!local) {
    env->ExceptionClear();
    __android_log_print(ANDROID_LOG_WARN, "CrossPointStorage", "StorageBridge class not found");
    return;
  }
  g_storageClass = static_cast<jclass>(env->NewGlobalRef(local));
  env->DeleteLocalRef(local);
  g_openAllFiles = env->GetStaticMethodID(g_storageClass, "openAllFilesSettings", "()V");
  if (env->ExceptionCheck()) {
    env->ExceptionClear();
    g_storageClass = nullptr;
  }
}

void openAllFilesSettings() {
  if (!g_storageVm || !g_storageClass || !g_openAllFiles) return;
  JNIEnv* env = nullptr;
  bool detach = false;
  const jint st = g_storageVm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6);
  if (st == JNI_EDETACHED) {
    if (g_storageVm->AttachCurrentThread(&env, nullptr) != JNI_OK) return;
    detach = true;
  } else if (st != JNI_OK) {
    return;
  }
  env->CallStaticVoidMethod(g_storageClass, g_openAllFiles);
  if (env->ExceptionCheck()) env->ExceptionClear();
  if (detach) g_storageVm->DetachCurrentThread();
}

}  // namespace storage_bridge
