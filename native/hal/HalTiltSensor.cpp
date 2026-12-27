#include "HalTiltSensor.h"

#include <Logging.h>
#include <android/log.h>
#include <jni.h>

#include <cmath>

HalTiltSensor halTiltSensor;  // Singleton instance

// ---------------------------------------------------------------- gyroscope bridge (ImuBridge.java)
namespace {
JavaVM* g_imuVm = nullptr;
jclass g_imuClass = nullptr;
jmethodID g_imuHas = nullptr;
jmethodID g_imuEnable = nullptr;
jmethodID g_imuDisable = nullptr;
jmethodID g_imuPoll = nullptr;
jmethodID g_imuSampleX = nullptr;
jmethodID g_imuSampleY = nullptr;
jmethodID g_imuSampleZ = nullptr;
bool g_imuInitFailed = false;

// Runs `fn` with a JNIEnv for the calling native thread (attaches it once).
template <typename Fn>
bool withImuEnv(Fn&& fn) {
  if (!g_imuVm || !g_imuClass) return false;
  JNIEnv* env = nullptr;
  bool detach = false;
  const jint st = g_imuVm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6);
  if (st == JNI_EDETACHED) {
    if (g_imuVm->AttachCurrentThread(&env, nullptr) != JNI_OK) return false;
    detach = true;
  } else if (st != JNI_OK || !env) {
    return false;
  }
  const bool ok = fn(env);
  if (env->ExceptionCheck()) env->ExceptionClear();
  if (detach) g_imuVm->DetachCurrentThread();
  return ok;
}

bool imuHasGyroscope() {
  bool has = false;
  withImuEnv([&](JNIEnv* env) {
    has = env->CallStaticBooleanMethod(g_imuClass, g_imuHas) == JNI_TRUE;
    return true;
  });
  return has;
}

bool imuEnable() {
  bool ok = false;
  withImuEnv([&](JNIEnv* env) {
    ok = env->CallStaticBooleanMethod(g_imuClass, g_imuEnable) == JNI_TRUE;
    return true;
  });
  return ok;
}

void imuDisable() {
  withImuEnv([&](JNIEnv* env) {
    env->CallStaticVoidMethod(g_imuClass, g_imuDisable);
    return true;
  });
}

// Returns the newest gyroscope sample (deg/s) when one arrived since the last call.
bool imuRead(float& gx, float& gy, float& gz) {
  float x = 0, y = 0, z = 0;
  const bool ok = withImuEnv([&](JNIEnv* env) {
    if (env->CallStaticBooleanMethod(g_imuClass, g_imuPoll) != JNI_TRUE) return false;
    x = env->CallStaticFloatMethod(g_imuClass, g_imuSampleX);
    y = env->CallStaticFloatMethod(g_imuClass, g_imuSampleY);
    z = env->CallStaticFloatMethod(g_imuClass, g_imuSampleZ);
    return true;
  });
  if (!ok) return false;
  gx = x;
  gy = y;
  gz = z;
  return true;
}
}  // namespace

void setImuBridgeVm(JavaVM* vm) { g_imuVm = vm; }

// Must be called from JNI_OnLoad (thread with the app's class loader), like
// initWifiBridgeJni / initTlsBridgeJni.
void initImuBridgeJni(JNIEnv* env) {
  if (!env || g_imuClass) return;
  jclass local = env->FindClass("com/crosspoint/reader/ImuBridge");
  if (!local) {
    env->ExceptionClear();
    g_imuInitFailed = true;
    __android_log_print(ANDROID_LOG_WARN, "CrossPointImu", "ImuBridge class not found");
    return;
  }
  g_imuClass = static_cast<jclass>(env->NewGlobalRef(local));
  env->DeleteLocalRef(local);
  g_imuHas = env->GetStaticMethodID(g_imuClass, "hasGyroscope", "()Z");
  g_imuEnable = env->GetStaticMethodID(g_imuClass, "enable", "()Z");
  g_imuDisable = env->GetStaticMethodID(g_imuClass, "disable", "()V");
  g_imuPoll = env->GetStaticMethodID(g_imuClass, "poll", "()Z");
  g_imuSampleX = env->GetStaticMethodID(g_imuClass, "sampleX", "()F");
  g_imuSampleY = env->GetStaticMethodID(g_imuClass, "sampleY", "()F");
  g_imuSampleZ = env->GetStaticMethodID(g_imuClass, "sampleZ", "()F");
  if (env->ExceptionCheck()) {
    env->ExceptionClear();
    g_imuClass = nullptr;
    g_imuInitFailed = true;
    __android_log_print(ANDROID_LOG_WARN, "CrossPointImu", "ImuBridge methods not found");
  }
}

// ---------------------------------------------------------------- upstream tilt state machine

bool HalTiltSensor::readGyro(float& gx, float& gy, float& gz) const { return imuRead(gx, gy, gz); }

void HalTiltSensor::begin() {
  if (g_imuInitFailed || !g_imuClass) {
    LOG_ERR("GYR", "Android gyroscope bridge not available");
    return;
  }
  // The gyroscope itself reports presence; sampling stays off (listener
  // unregistered) until tilt page turn wakes it, so a disabled IMU does not
  // drain the battery.
  if (!imuHasGyroscope()) {
    LOG_ERR("GYR", "Phone has no gyroscope");
    return;
  }
  _available = true;
  _initMs = millis();
  _lastPollMs = millis();
  LOG_INF("GYR", "Android gyroscope initialized");
}

bool HalTiltSensor::wake() {
  if (!_available) {
    return false;
  }
  if (!imuEnable()) {
    LOG_ERR("GYR", "IMU wake failed");
    return false;
  }
  _lastPollMs = millis();
  _lastTiltMs = millis();
  _wakeMs = millis();
  _isAwake = true;
  return true;
}

bool HalTiltSensor::deepSleep() {
  if (!_available) {
    return false;
  }
  imuDisable();
  clearPendingEvents();
  _inTilt = false;
  _isAwake = false;
  return true;
}

void HalTiltSensor::update(const uint8_t mode, const uint8_t orientation, const bool inReader) {
  if (!_available) {
    return;
  }

  // State machine: sample only while tilt is enabled AND a reader is open.
  // (The ESP32 firmware keeps the IMU awake whenever tilt is enabled; on
  // Android the launcher stays in the foreground all day, so the phone's
  // gyroscope is stopped again as soon as the reader is left.)
  const bool wantSampling = (mode != CrossPointTiltPageTurn::TILT_OFF) && inReader;
  if (wantSampling && !_isAwake) {
    _isAwake = wake();
    return;
  }
  if (!wantSampling) {
    if (_isAwake) deepSleep();
    return;
  }

  const unsigned long now = millis();
  // Stabilization: discard readings during gyro startup transient
  if ((now - _wakeMs) < WAKE_STABILIZE_MS) {
    return;
  }

  if ((now - _lastPollMs) < POLL_INTERVAL_MS) {
    return;
  }
  _lastPollMs = now;

  float gx, gy, gz;
  if (!readGyro(gx, gy, gz)) {
    return;
  }

  // Map the gyro axis to left/right tilt based on reader orientation.
  // Same axis convention as the upstream X3 layout: X = left/right in
  // portrait, Y = left/right in landscape.
  float tiltAxis;
  switch (orientation) {
    case CrossPointOrientation::PORTRAIT:
      tiltAxis = mode == CrossPointTiltPageTurn::TILT_INVERTED ? -gx : gx;
      break;
    case CrossPointOrientation::INVERTED:
      tiltAxis = mode == CrossPointTiltPageTurn::TILT_INVERTED ? gx : -gx;
      break;
    case CrossPointOrientation::LANDSCAPE_CW:
      tiltAxis = mode == CrossPointTiltPageTurn::TILT_INVERTED ? gy : -gy;
      break;
    case CrossPointOrientation::LANDSCAPE_CCW:
      tiltAxis = mode == CrossPointTiltPageTurn::TILT_INVERTED ? -gy : gy;
      break;
    default:
      tiltAxis = gx;
      break;
  }

  if (_inTilt) {
    // Wait for device to return to neutral before allowing next trigger
    if (fabsf(tiltAxis) < NEUTRAL_RATE_DPS) {
      _inTilt = false;
    }
  } else {
    // Check for new tilt gesture (with cooldown)
    if ((now - _lastTiltMs) >= COOLDOWN_MS) {
      if (tiltAxis > RATE_THRESHOLD_DPS) {
        _tiltForwardEvent = true;
        _hadActivity = true;
        _inTilt = true;
        _lastTiltMs = now;
        LOG_INF("GYR", "Forward Trigger=(%.1f) dps", tiltAxis);
      } else if (tiltAxis < -RATE_THRESHOLD_DPS) {
        _tiltBackEvent = true;
        _hadActivity = true;
        _inTilt = true;
        _lastTiltMs = now;
        LOG_INF("GYR", "Backward Trigger=(%.1f) dps", tiltAxis);
      }
    }
  }
}

bool HalTiltSensor::wasTiltedForward() {
  const bool val = _tiltForwardEvent;
  _tiltForwardEvent = false;
  return val;
}

bool HalTiltSensor::wasTiltedBack() {
  const bool val = _tiltBackEvent;
  _tiltBackEvent = false;
  return val;
}

bool HalTiltSensor::hadActivity() {
  const bool val = _hadActivity;
  _hadActivity = false;
  return val;
}

void HalTiltSensor::clearPendingEvents() {
  _tiltForwardEvent = false;
  _tiltBackEvent = false;
  _hadActivity = false;
  // Intentionally preserve _inTilt so a held tilt doesn't retrigger on next poll
}
