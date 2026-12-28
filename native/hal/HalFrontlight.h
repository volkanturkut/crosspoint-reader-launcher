#pragma once
// Android HalFrontlight: the firmware's frontlight controls drive the phone.
// Brightness maps to the per-window screen brightness override and warmth to an
// amber colour-matrix tint over the page (BrightnessBridge.java). present() and
// hasColorTemperature() are true, so every upstream frontlight UI (control
// centre panel, reader menu, settings, edge swipes, plugins) is available.
#include <Arduino.h>

class HalFrontlight {
 public:
  static HalFrontlight& getInstance() { return instance; }

  void begin(uint8_t brightness, uint8_t warmth, bool on);

  bool present() const { return true; }
  bool hasColorTemperature() const { return true; }

  void setBrightness(uint8_t percent);
  void setWarmth(uint8_t warmPercent);
  void setOn(bool on);

  uint8_t brightness() const { return lastBrightness; }
  uint8_t warmth() const { return lastWarmth; }
  bool isOn() const { return lit; }

  // Pushes the current state to Java when it changed since the last push
  // (covers settings changed through the web API or edge slides).
  void sync();

 private:
  HalFrontlight() = default;

  void push();

  uint8_t lastBrightness = 60;
  uint8_t lastWarmth = 50;
  bool lit = false;
  bool pushedOnce = false;
  bool pushedOn = false;
  uint8_t pushedBrightness = 0;
  uint8_t pushedWarmth = 0;

  static HalFrontlight instance;
};

#define Frontlight HalFrontlight::getInstance()

// JNI hooks (JNI_OnLoad in app.cpp), like the Wi-Fi / TLS / IMU bridges.
// Parameters are JavaVM* / JNIEnv*; typed void* here so firmware code that
// includes this header does not need <jni.h>.
void setBrightnessBridgeVm(void* vm);
void initBrightnessBridgeJni(void* env);
