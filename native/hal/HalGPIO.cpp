#include <HalGPIO.h>

#include <HalDisplay.h>

#include <cmath>
#include <mutex>

HalGPIO gpio;

namespace {
std::mutex g_inputMutex;
// Physical panel size, sized to the phone at startup (see HalDisplay::configure).
inline float nativeW() { return static_cast<float>(display.getDisplayWidth()); }
inline float nativeH() { return static_cast<float>(display.getDisplayHeight()); }
#define kNativeW nativeW()
#define kNativeH nativeH()
inline bool bit(uint32_t mask, uint8_t i) { return (mask & (1u << i)) != 0; }
inline float clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }
}  // namespace

// ---------------------------------------------------------------- buttons
// Android key events arrive asynchronously on the UI thread. A tap (down then
// up) can land entirely between two firmware loop polls, so the shim keeps the
// real state (phys_) apart from the debounced state (down_) the firmware sees:
// a latched press stays "down" for one poll even if the key is already up
// again, and is released on the next poll. Both wasPressed() and wasReleased()
// therefore fire once for a quick tap, like a human press on the physical keys.
void HalGPIO::postButton(uint8_t button, bool down) {
  if (button >= BTN_COUNT) return;
  std::lock_guard<std::mutex> lock(g_inputMutex);
  phys_[button] = down;
  if (down) {
    pendingPressMask_ |= (1u << button);
    touchEdge_ = true;
  }
}

void HalGPIO::postTouch(uint8_t action, float nx, float ny) {
  std::lock_guard<std::mutex> lock(g_inputMutex);
  touchQueue_.push_back({action, clamp01(nx), clamp01(ny)});
  touchEdge_ = true;
}

// ---------------------------------------------------------------- update
void HalGPIO::update() {
  std::lock_guard<std::mutex> lock(g_inputMutex);
  const unsigned long now = millis();

  // ---- buttons
  anyPressed_ = false;
  heldMs_ = 0;
  const uint32_t latched = pendingPressMask_;
  pendingPressMask_ = 0;
  for (uint8_t i = 0; i < BTN_COUNT; i++) {
    const bool phys = phys_[i];
    bool next = down_[i];
    if (bit(latched, i) && !down_[i]) {
      next = true;  // a new press was latched since the last poll
    } else if (down_[i] && !phys) {
      next = false;  // the key is physically up again: emit the release now
    }
    pressedEdge_[i] = next && !down_[i];
    releasedEdge_[i] = !next && down_[i];
    if (pressedEdge_[i]) pressedAt_[i] = now;
    if (next) {
      anyPressed_ = true;
      const unsigned long held = now - pressedAt_[i];
      if (held > heldMs_) heldMs_ = held;
    }
    down_[i] = next;
  }

  // ---- touch: clear the one-shot flags of the previous poll, then consume
  // every queued MotionEvent in order (all stamped with this poll's time).
  touchDownEvent_ = false;
  touchReleasedEvent_ = false;
  tapEvent_ = false;
  swipeEvent_ = false;
  longPressEvent_ = false;
  activity_ = false;

  auto trackMovement = [&]() {
    const float dx = (curX_ - downX_) * kNativeW;
    const float dy = (curY_ - downY_) * kNativeH;
    const float adx = std::fabs(dx), ady = std::fabs(dy);
    if (adx > TOUCH_TAP_SLOP_PX || ady > TOUCH_TAP_SLOP_PX) movedBeyondTapSlop_ = true;
    if (adx > TOUCH_TAP_RELEASE_SLOP_PX || ady > TOUCH_TAP_RELEASE_SLOP_PX) movedBeyondReleaseSlop_ = true;
  };

  while (!touchQueue_.empty()) {
    const TouchEvent ev = touchQueue_.front();
    touchQueue_.pop_front();
    frameTime_ = static_cast<uint32_t>(now);
    switch (ev.action) {
      case TOUCH_DOWN:
        touchPressed_ = true;
        downX_ = curX_ = ev.x;
        downY_ = curY_ = ev.y;
        downAt_ = now;
        movedBeyondTapSlop_ = movedBeyondReleaseSlop_ = false;
        longPressFired_ = false;
        suppressed_ = false;
        touchDownEvent_ = true;
        activity_ = true;
        break;
      case TOUCH_MOVE:
        if (!touchPressed_) break;
        curX_ = ev.x;
        curY_ = ev.y;
        trackMovement();
        activity_ = true;
        break;
      case TOUCH_UP:
      case TOUCH_CANCEL: {
        if (!touchPressed_) break;
        curX_ = ev.x;
        curY_ = ev.y;
        trackMovement();
        const unsigned long held = now - downAt_;
        lastHeldMs_ = held;
        touchPressed_ = false;
        touchReleasedEvent_ = true;
        activity_ = true;
        if (ev.action == TOUCH_UP && !suppressed_) {
          // Tap: released without reaching the swipe distance. Swipe: a flick of
          // at least TOUCH_SWIPE_MIN_PX finished within TOUCH_SWIPE_MAX_MS.
          if (!movedBeyondReleaseSlop_) tapEvent_ = true;
          const float adx = std::fabs((curX_ - downX_) * kNativeW);
          const float ady = std::fabs((curY_ - downY_) * kNativeH);
          if (held <= TOUCH_SWIPE_MAX_MS && (adx >= TOUCH_SWIPE_MIN_PX || ady >= TOUCH_SWIPE_MIN_PX)) {
            swipeEvent_ = true;
            swipeEndX_ = curX_;
            swipeEndY_ = curY_;
          }
        }
        // The suppress latch lasts until the contact is fully over.
        suppressed_ = false;
        break;
      }
      default:
        break;
    }
  }

  // Long press: fires once per contact while the finger is still down and has
  // stayed within the tap slop for TOUCH_LONG_PRESS_MS.
  if (touchPressed_ && !movedBeyondTapSlop_ && !longPressFired_ && !suppressed_ &&
      now - downAt_ >= TOUCH_LONG_PRESS_MS) {
    longPressFired_ = true;
    longPressEvent_ = true;
    activity_ = true;
  }
}

// ---------------------------------------------------------------- buttons API
bool HalGPIO::isPressed(uint8_t b) const { return b < BTN_COUNT && down_[b]; }
bool HalGPIO::wasPressed(uint8_t b) const { return b < BTN_COUNT && pressedEdge_[b]; }
bool HalGPIO::wasReleased(uint8_t b) const { return b < BTN_COUNT && releasedEdge_[b]; }
bool HalGPIO::wasAnyPressed() const {
  for (uint8_t i = 0; i < BTN_COUNT; i++)
    if (pressedEdge_[i]) return true;
  return false;
}
bool HalGPIO::wasAnyReleased() const {
  for (uint8_t i = 0; i < BTN_COUNT; i++)
    if (releasedEdge_[i]) return true;
  return false;
}
unsigned long HalGPIO::getHeldTime() const { return heldMs_; }
unsigned long HalGPIO::getPowerButtonHeldTime() const { return isPressed(BTN_POWER) ? heldMs_ : 0; }

bool HalGPIO::rawInputActive() {
  std::lock_guard<std::mutex> lock(g_inputMutex);
  if (pendingPressMask_ != 0 || !touchQueue_.empty()) return true;
  for (uint8_t i = 0; i < BTN_COUNT; i++)
    if (down_[i]) return true;
  return touchPressed_;
}

// ---------------------------------------------------------------- touch API
bool HalGPIO::wasTouchTap(float& nx, float& ny) const {
  if (!tapEvent_) return false;
  nx = downX_;
  ny = downY_;
  return true;
}

bool HalGPIO::wasTouchDown(float& nx, float& ny) const {
  if (!touchDownEvent_) return false;
  nx = downX_;
  ny = downY_;
  return true;
}

bool HalGPIO::wasTouchReleased() const { return touchReleasedEvent_; }

bool HalGPIO::isTouchTapCandidate(float& nx, float& ny, unsigned long& heldMs) const {
  if (!touchPressed_ || movedBeyondTapSlop_ || suppressed_) return false;
  nx = downX_;
  ny = downY_;
  heldMs = millis() - downAt_;
  return true;
}

bool HalGPIO::isTouchHeldAt(float& nx, float& ny) const {
  if (!touchPressed_ || suppressed_) return false;
  nx = curX_;
  ny = curY_;
  return true;
}

bool HalGPIO::wasTouchLongPress(float& nx, float& ny) const {
  if (!longPressEvent_) return false;
  nx = downX_;
  ny = downY_;
  return true;
}

void HalGPIO::suppressTouchContact() {
  if (touchPressed_ || touchReleasedEvent_) suppressed_ = true;
}

void HalGPIO::discardBufferedTouch() {
  std::lock_guard<std::mutex> lock(g_inputMutex);
  touchQueue_.clear();
  touchPressed_ = false;
  suppressed_ = false;
  touchDownEvent_ = touchReleasedEvent_ = tapEvent_ = swipeEvent_ = longPressEvent_ = false;
}

bool HalGPIO::wasSwipe(float& nxStart, float& nyStart, float& nxEnd, float& nyEnd) const {
  if (!swipeEvent_) return false;
  nxStart = downX_;
  nyStart = downY_;
  nxEnd = swipeEndX_;
  nyEnd = swipeEndY_;
  return true;
}

void HalGPIO::postPinch(const float scale) {
  std::lock_guard<std::mutex> lock(g_inputMutex);
  pinchPending_ = true;
  pinchScale_ = scale;
  activity_ = true;
}

bool HalGPIO::wasPinch(float& scale) const {
  std::lock_guard<std::mutex> lock(g_inputMutex);
  if (!pinchPending_) return false;
  pinchPending_ = false;
  scale = pinchScale_;
  return true;
}
