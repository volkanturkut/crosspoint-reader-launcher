#pragma once
// Android HalTiltSensor: the phone's accelerometer is not wired to the
// firmware's tilt page-turn feature; the sensor reports unavailable.
#include <Arduino.h>

namespace CrossPointOrientation {
enum Value : uint8_t { PORTRAIT = 0, LANDSCAPE_CW = 1, INVERTED = 2, LANDSCAPE_CCW = 3 };
}
namespace CrossPointTiltPageTurn {
enum Value : uint8_t { TILT_OFF = 0, TILT_NORMAL = 1, TILT_INVERTED = 2 };
}

class HalTiltSensor {
 public:
  void begin() {}
  bool wake() { return false; }
  bool deepSleep() { return false; }
  bool isAvailable() const { return false; }
  void update(uint8_t, uint8_t, bool) {}
  bool wasTiltedForward() { return false; }
  bool wasTiltedBack() { return false; }
  bool hadActivity() { return false; }
  void clearPendingEvents() {}
};

extern HalTiltSensor halTiltSensor;
