#pragma once
// Android HalPowerManager: no CPU frequency scaling or deep sleep on a phone.
// "Sleep" on the firmware maps to the host activity going to the background.
#include <Arduino.h>

#include "HalGPIO.h"

class HalPowerManager {
 public:
  static constexpr int LOW_POWER_FREQ = 10;
  static constexpr unsigned long IDLE_POWER_SAVING_MS = 3000;
  static constexpr unsigned long BATTERY_POLL_MS = 1500;

  void begin() {}
  void setPowerSaving(bool enabled) { lowPower_ = enabled; }
  bool isLowPower() const { return lowPower_; }
  void startDeepSleep(HalGPIO& gpio, bool wakeOnHeldButton = false) const;
  uint16_t getBatteryPercentage() const;
  bool readBatteryPercentage(uint16_t& percent) const;

  class Lock {
    bool valid = false;

   public:
    explicit Lock();
    ~Lock();
    Lock(const Lock&) = delete;
    Lock& operator=(const Lock&) = delete;
  };

 private:
  bool lowPower_ = false;
};

extern HalPowerManager powerManager;
