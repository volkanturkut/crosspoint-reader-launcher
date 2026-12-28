#pragma once
// Android HalHaptics: the firmware's touch feedback (HapticFeedback.h) drives
// the phone's vibrator through HapticBridge.java. Replaces the upstream header,
// which is compiled out for emulated builds and ESP32 PWM motors.

#include <BoardConfig.h>

#include <cstdint>

class HalHaptics {
 public:
  // Long-press: a short double pulse, like the Metalio E-Ink4-Plus.
  static void longPress(bool enabled, uint8_t intensity);
  // Tap / list selection: one short pulse; smaller for light intensity.
  static void feedback(bool enabled, bool pressed, uint8_t intensity);
};

// JNI hooks (JNI_OnLoad in app.cpp).
void setHapticBridgeVm(void* vm);
void initHapticBridgeJni(void* env);
