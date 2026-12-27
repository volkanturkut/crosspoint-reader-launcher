#include <HalPowerManager.h>

#include <android/log.h>

#include <atomic>

HalPowerManager powerManager;

// Written by the Java host (BatteryManager) through JNI; read by the firmware's
// status bar.
std::atomic<int> g_batteryPercent{100};
void setAndroidBatteryPercent(int percent) {
  g_batteryPercent = percent < 0 ? 0 : (percent > 100 ? 100 : percent);
}

void HalPowerManager::startDeepSleep(HalGPIO&, bool) const {
  // On Android the host activity owns the screen; nothing to power down here.
  __android_log_print(ANDROID_LOG_INFO, "CrossPoint", "powerManager: startDeepSleep ignored on Android");
}

uint16_t HalPowerManager::getBatteryPercentage() const {
  uint16_t percent = 0;
  readBatteryPercentage(percent);
  return percent;
}

bool HalPowerManager::readBatteryPercentage(uint16_t& percent) const {
  percent = static_cast<uint16_t>(g_batteryPercent.load());
  return true;
}

HalPowerManager::Lock::Lock() : valid(true) {}
HalPowerManager::Lock::~Lock() = default;
