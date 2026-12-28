#pragma once
// Android APK update helpers used by the firmware (OtaUpdater.cpp Android branch
// and the Settings "Install APK from Storage" action).
//
// The download sink is fed by the firmware's own TLS client in small chunks and
// flushed to Java in 64 KB blocks; finishAndInstall() validates the file and
// opens Android's package installer. pickFromStorage() opens the system document
// picker. Implemented in native/src/apk_install_android.cpp over
// ApkInstallBridge.java.
#include <cstddef>
#include <cstdint>

namespace apk_update {

// Download sink (OtaUpdater::installUpdate on Android).
bool sinkBegin();
bool sinkWrite(const uint8_t* data, size_t len);
bool sinkFinishAndInstall();
void sinkAbort();

// Settings -> "Install APK from Storage": system document picker.
void pickFromStorage();

// JNI hooks (JNI_OnLoad in app.cpp).
void setApkBridgeVm(void* vm);
void initApkBridgeJni(void* env);

}  // namespace apk_update
