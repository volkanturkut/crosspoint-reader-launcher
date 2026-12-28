// Android implementation of CrossPoint's input HAL.
//
// The firmware is built with FREEINK_CAP_TOUCH=1 on the Xteink X4 profile, so
// its own touch code paths (tap zones, list rows, toolbar buttons, keyboard)
// are active. This HAL feeds them from Android MotionEvents, classifying them
// exactly like the SDK's touch controller layer does:
//   touch-down -> tap (release within slop) / swipe / long press (500 ms)
// Coordinates are normalised 0..1 in the panel's native 800x480 frame, which is
// what GfxRenderer::tapToLogical() expects. Buttons come from key events.
#pragma once

#include <Arduino.h>
// Upstream HalGPIO.h pulls BoardConfig.h in through InputManager.h; firmware
// headers such as MappedInputManager.h rely on that to see FREEINK_CAP_* macros.
#include <BoardConfig.h>

#include <cstdint>
#include <deque>

class HalGPIO {
 public:
  enum class DeviceType : uint8_t { X4, X3 };
  enum class WakeupReason { PowerButton, AfterFlash, AfterUSBPower, Other };

  static constexpr uint8_t BTN_BACK = 0;
  static constexpr uint8_t BTN_CONFIRM = 1;
  static constexpr uint8_t BTN_LEFT = 2;
  static constexpr uint8_t BTN_RIGHT = 3;
  static constexpr uint8_t BTN_UP = 4;
  static constexpr uint8_t BTN_DOWN = 5;
  static constexpr uint8_t BTN_POWER = 6;
  static constexpr uint8_t BTN_PAGE_PREV = 7;
  static constexpr uint8_t BTN_PAGE_NEXT = 8;
  static constexpr uint8_t BTN_COUNT = 9;

  // Touch event actions posted from Android.
  enum TouchAction : uint8_t { TOUCH_DOWN = 0, TOUCH_MOVE = 1, TOUCH_UP = 2, TOUCH_CANCEL = 3 };

  // Thresholds copied from the SDK InputManager (native panel pixels / ms).
  static constexpr int TOUCH_TAP_SLOP_PX = 28;
  static constexpr int TOUCH_SWIPE_MIN_PX = 60;
  static constexpr int TOUCH_TAP_RELEASE_SLOP_PX = TOUCH_SWIPE_MIN_PX - 1;
  static constexpr unsigned long TOUCH_LONG_PRESS_MS = 500;
  static constexpr unsigned long TOUCH_SWIPE_MAX_MS = 700;

  HalGPIO() = default;

  bool deviceIsX3() const { return false; }
  bool deviceIsX4() const { return true; }
  bool isXteinkDevice() const { return false; }
  bool hasEdgeSideButtons() const { return false; }

  void begin() {}
  void prepareForDeepSleep() {}
  void update();

  bool isPressed(uint8_t buttonIndex) const;
  bool wasPressed(uint8_t buttonIndex) const;
  bool wasReleased(uint8_t buttonIndex) const;
  bool wasAnyPressed() const;
  bool wasAnyReleased() const;
  unsigned long getHeldTime() const;
  unsigned long getPowerButtonHeldTime() const;
  bool isPowerButtonPhysicallyPressed() const { return isPressed(BTN_POWER); }
  bool rawInputActive();
  bool consumeTouchEdge() {
    const bool e = touchEdge_;
    touchEdge_ = false;
    return e;
  }

  // ---- touch (the Android host is the touch controller)
  bool hasTouch() const { return true; }
  bool hasHomeKey() const { return false; }
  bool hasToggleSwitch() const { return false; }
  bool isToggleSwitchOn() const { return false; }
  bool wasHomeKeyPressed() const { return false; }
  bool wasHomeKeyTapped() const { return false; }
  bool wasHomeKeyLongPressed() const { return false; }
  bool wasTouchTap(float& nx, float& ny) const;
  bool wasTouchDown(float& nx, float& ny) const;
  bool wasCapacitivePagePressed() const { return false; }
  bool isCapacitivePagePressed(uint8_t) const { return false; }
  bool wasTouchReleased() const;
  bool isTouchTapCandidate(float& nx, float& ny, unsigned long& heldMs) const;
  bool isTouchHeldAt(float& nx, float& ny) const;
  bool wasTouchLongPress(float& nx, float& ny) const;
  void suppressTouchContact();
  void discardBufferedTouch();
  uint32_t touchFrameTime() const { return frameTime_; }
  unsigned long lastTouchHeldMs() const { return lastHeldMs_; }
  bool wasSwipe(float& nxStart, float& nyStart, float& nxEnd, float& nyEnd) const;
  // Two-finger pinch on release (multi-touch boards): scale < 1 pinched in,
  // > 1 spread apart. Consumed on read (one-shot event).
  bool wasPinch(float& scale) const;
  // Posted from the Android host (nativePinch in app.cpp) after classifying a
  // two-contact gesture with the SDK's MultiTouchGestureMath (classifyPinch).
  void postPinch(float scale);
  bool wasTouchActivity() const { return activity_; }
  void setSharedConfirmPowerShortPressEmitsPower(bool) {}
  bool verifyPowerButtonWakeup(unsigned long) { return true; }
  bool isUsbConnected() const { return usbConnected_; }
  bool coldBootImpliesPowerButton() const { return false; }
  bool wasUsbStateChanged() const { return false; }
  WakeupReason getWakeupReason() const { return WakeupReason::Other; }

  // ---- Android host API: called from JNI on any thread.
  void postButton(uint8_t button, bool down);
  // action: TouchAction; nx, ny: normalised 0..1 in the native 800x480 frame.
  void postTouch(uint8_t action, float nx, float ny);
  void setUsbConnected(bool connected) { usbConnected_ = connected; }

 private:
  struct TouchEvent {
    uint8_t action;
    float x, y;
  };

  // Buttons: phys_ is what Android reports; down_ is the debounced state the
  // firmware sees (a quick tap stays down for one poll so both edges fire).
  bool phys_[BTN_COUNT] = {};
  bool down_[BTN_COUNT] = {};
  bool pressedEdge_[BTN_COUNT] = {};
  bool releasedEdge_[BTN_COUNT] = {};
  uint32_t pendingPressMask_ = 0;
  unsigned long pressedAt_[BTN_COUNT] = {};
  unsigned long heldMs_ = 0;
  bool anyPressed_ = false;
  bool touchEdge_ = false;
  bool usbConnected_ = true;

  // Touch state, updated in update().
  std::deque<TouchEvent> touchQueue_;
  bool touchPressed_ = false;
  float downX_ = 0, downY_ = 0, curX_ = 0, curY_ = 0;
  unsigned long downAt_ = 0;
  unsigned long lastHeldMs_ = 0;
  unsigned long frameTime_ = 0;
  bool movedBeyondTapSlop_ = false;
  bool movedBeyondReleaseSlop_ = false;
  bool longPressFired_ = false;
  bool suppressed_ = false;
  bool touchDownEvent_ = false;
  bool touchReleasedEvent_ = false;
  bool tapEvent_ = false;
  bool swipeEvent_ = false;
  bool longPressEvent_ = false;
  bool activity_ = false;
  float swipeEndX_ = 0, swipeEndY_ = 0;

  // Two-finger pinch (set by postPinch from the Android host, consumed by wasPinch).
  mutable bool pinchPending_ = false;
  mutable float pinchScale_ = 1.0f;
};

extern HalGPIO gpio;
