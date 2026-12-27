#pragma once
// Android HalFrontlight: an AMOLED phone has no e-ink front light. present() is
// false so the firmware hides its front-light controls.
#include <Arduino.h>

class HalFrontlight {
 public:
  static HalFrontlight& getInstance() {
    static HalFrontlight instance;
    return instance;
  }
  void begin(uint8_t brightness, uint8_t warmth, bool on) {
    lastBrightness = brightness;
    lastWarmth = warmth;
    lit = on;
  }
  bool present() const { return false; }
  bool hasColorTemperature() const { return false; }
  void setBrightness(uint8_t percent) { lastBrightness = percent; }
  void setWarmth(uint8_t warmPercent) { lastWarmth = warmPercent; }
  void setOn(bool on) { lit = on; }
  uint8_t brightness() const { return lastBrightness; }
  uint8_t warmth() const { return lastWarmth; }
  bool isOn() const { return lit; }

 private:
  HalFrontlight() = default;
  uint8_t lastBrightness = 60;
  uint8_t lastWarmth = 0;
  bool lit = false;
};

#define Frontlight HalFrontlight::getInstance()
