// Android implementation of CrossPoint's display HAL.
//
// The firmware's GfxRenderer draws into the Xteink X4's physical 800x480 1-bit
// framebuffer (MSB = left pixel, 1 = white). "Refreshing the panel" hands that
// buffer to the Android host, which rotates it to 480x800 portrait and scales
// it to the phone screen. Text anti-aliasing and grayscale images use the
// e-paper overlay planes: the firmware draws LSB/MSB mask planes and the host
// composites them into four luminance levels (see nativeCopyFrame in app.cpp).
#pragma once

#include <BoardConfig.h>

#include <cstddef>
#include <cstdint>

namespace freeink {
enum class GrayscaleMode : uint8_t { Overlay, Absolute, Direct };
enum class GrayscaleEncoding : uint8_t { Unsupported, OverlayMasks, AbsolutePlanes };
enum class GrayscaleBase : uint8_t { Separate, Combined };

struct GrayscaleCapabilities {
  GrayscaleEncoding encoding = GrayscaleEncoding::Unsupported;
  GrayscaleBase base = GrayscaleBase::Separate;
  bool stripUploads = false;
  bool asyncBase = false;
  bool stagingWhileBusy = false;
  constexpr bool supported() const { return encoding != GrayscaleEncoding::Unsupported; }
};
}  // namespace freeink

class HalDisplay {
 public:
  using GrayscaleMode = freeink::GrayscaleMode;
  using GrayscaleCapabilities = freeink::GrayscaleCapabilities;
  using GrayscaleBase = freeink::GrayscaleBase;
  using GrayscaleEncoding = freeink::GrayscaleEncoding;

  enum RefreshMode {
    FULL_REFRESH,
    HALF_REFRESH,
    FAST_REFRESH,
  };

  // Panel controllers the firmware can drive (mirrors the SDK's enum); Android
  // is not an e-paper panel, so getController() reports None.
  enum class Controller : uint8_t {
    SSD1677 = 0,
    UC8253 = 2,
    ED2208 = 3,
    LgfxEpd = 4,
    IT8951 = 5,
    UC8279 = 6,
    UC8179 = 7,
    UC8279C = 8,
    Epdiy = 9,
    None = 255,
  };
  Controller getController() const { return Controller::None; }

#ifndef CROSSPOINT_GRAY_UI
#define CROSSPOINT_GRAY_UI 0
#endif
#ifndef CROSSPOINT_HIRES_UI_ICONS
#define CROSSPOINT_HIRES_UI_ICONS 0
#endif
#ifndef CROSSPOINT_UI_SCALE
#define CROSSPOINT_UI_SCALE 0
#endif
#ifndef CROSSPOINT_GRAY16_TUNING
#define CROSSPOINT_GRAY16_TUNING 0
#endif

  // Board UI scale (X4 Pro profile: 1.2 - the firmware's scaled touch UI, as
  // on the Metalio E-Ink4-Plus) when CROSSPOINT_UI_SCALE is on.
  static constexpr float UI_SCALE = CROSSPOINT_UI_SCALE ? BoardConfig::DEFAULT_DEVICE.uiScale : 1.0f;
  // Default physical panel layout, matching the Xteink X4: 800x480 landscape,
  // 1 bit per pixel, MSB = left pixel, 1 = white. GfxRenderer's default
  // "Portrait" orientation exposes 480x800 logical coordinates and rotates into
  // this. On Android the panel is sized to the phone's aspect ratio at startup
  // (configure()): portrait logical width stays 480 and the height grows to
  // fill the screen, so physical landscape = <portrait height> x 480.
  static constexpr uint16_t DISPLAY_WIDTH = 800;
  static constexpr uint16_t DISPLAY_HEIGHT = 480;
  static constexpr uint16_t DISPLAY_WIDTH_BYTES = DISPLAY_WIDTH / 8;
  static constexpr uint32_t BUFFER_SIZE = DISPLAY_WIDTH_BYTES * DISPLAY_HEIGHT;

  HalDisplay();
  ~HalDisplay();

  // Sizes the physical (landscape) panel; reallocates the buffers. Must run
  // before firmware setup (GfxRenderer::begin reads the dimensions).
  void configure(uint16_t landscapeWidth, uint16_t landscapeHeight);
  void begin(bool seamless = false);
  void clearScreen(uint8_t color = 0xFF) const;
  void drawImage(const uint8_t* imageData, uint16_t x, uint16_t y, uint16_t w, uint16_t h,
                 bool fromProgmem = false) const;

  // Present the framebuffer (or grayscale composite) to the Android screen.
  void displayBuffer(RefreshMode mode = RefreshMode::FAST_REFRESH, bool turnOffScreen = false);
  void displayWindow(uint16_t x, uint16_t y, uint16_t w, uint16_t h, bool turnOffScreen);
  void displayBufferAsync(RefreshMode mode = RefreshMode::FAST_REFRESH);
  void waitRefreshComplete();
  bool supportsAsyncRefresh() const { return false; }

  void setInverted(bool inverted) { inverted_ = inverted; }
  bool isInverted() const { return inverted_; }
  // Firmware logical orientation (GfxRenderer::Orientation: 0 Portrait,
  // 1 LandscapeCW, 2 PortraitInverted, 3 LandscapeCCW). The host rotates the
  // frame it shows and maps touches accordingly (nativeCopyFrame/nativeTouch).
  void setHostOrientation(uint8_t o) { hostOrientation_ = o & 3; }
  uint8_t hostOrientation() const { return hostOrientation_; }
  // E-paper panels use a reading waveform while book pages are shown; no-op here.
  void setReaderRefresh(bool) {}
  void setOverlayFullTone(bool) {}

  // Power management: on a phone the activity owns the screen.
  void deepSleep() {}
  void refreshVcom() {}
  void imageGrayLevels(uint8_t levels[4]) const {
    levels[0] = 0;
    levels[1] = 85;
    levels[2] = 170;
    levels[3] = 255;
  }
  void controllerIdle() {}

  uint8_t* getFrameBuffer() const { return frameBuffer_; }
  uint8_t* lendFrameBufferStorage(uint32_t* sizeOut);
  void returnFrameBufferStorage();

  // Overlay grayscale: the firmware renders the BW page (displayBuffer, kept as
  // the base), then renders LSB and MSB mask planes into the framebuffer and
  // hands them over with copyGrayscaleLsbBuffers/MsbBuffers; displayGrayBuffer
  // presents the composite.
  GrayscaleCapabilities grayscaleCapabilities(GrayscaleMode mode = GrayscaleMode::Overlay) const;
  void preconditionGrayscale() {}
  void preconditionGrayscale(uint16_t, uint16_t, uint16_t, uint16_t) {}
  bool displayGrayscaleBase(RefreshMode fallback = HALF_REFRESH, bool turnOffScreen = false) {
    displayBuffer(fallback, turnOffScreen);
    return true;
  }
  bool displayGrayscaleBase(GrayscaleMode mode, RefreshMode fallback = HALF_REFRESH, bool turnOffScreen = false) {
    return displayGrayscaleBase(fallback, turnOffScreen);
  }
  void copyGrayscaleLsbBuffers(const uint8_t* lsb);
  void copyGrayscaleMsbBuffers(const uint8_t* msb);
  void cleanupGrayscaleBuffers(const uint8_t*);
  void setGlassFrame(const uint8_t*) {}
  void displayGrayBuffer(bool turnOffScreen = false);
  void displayGrayBuffer(bool turnOffScreen, void (*idleWork)(void* ctx), void* ctx) {
    displayGrayBuffer(turnOffScreen);
    // The picture is on screen already; render the next page's planes now
    // (X4 Pro prerender). The idle work leaves the composite planes untouched.
    if (idleWork) idleWork(ctx);
  }
  bool displayRetainedGrayscaleOverlay(uint16_t, uint16_t, uint16_t, uint16_t, bool) { return false; }
  void writeGrayscalePlaneStrip(bool lsbPlane, const uint8_t* data, uint16_t yStart, uint16_t numRows);
  void grayscaleRevert() { grayActive_ = false; }

  // 16-level gray UI (the Metalio E-Ink4-Plus capability): the firmware composes
  // a packed 4-bit-per-pixel frame (2 pixels per byte, high nibble = left pixel,
  // 0 = paper .. 15 = ink). The Android host expands it into 16 true shades.
  bool supportsGray16Image() const { return true; }
  bool displayGray16Image(const uint8_t* levels, bool fast = false);
  bool displayGray16ImageAsync(const uint8_t* levels, bool fast = false);
  bool setGray16Levels(const uint8_t (*)[3]) { return false; }
  bool getGray16Levels(uint8_t (*)[3]) const { return false; }

  // Android host accessors for the grayscale composite.
  bool grayFrameActive() const { return grayActive_ && !gray16Active_; }
  const uint8_t* grayBase() const { return bwBase_; }
  const uint8_t* grayLsb() const { return lsb_; }
  const uint8_t* grayMsb() const { return msb_; }
  // 16-level frame (valid when gray16FrameActive()).
  bool gray16FrameActive() const { return gray16Active_; }
  const uint8_t* gray16Frame() const { return gray16_; }

  // Extra accessors the layout code expects from the SDK display object.
  uint16_t getDisplayWidth() const { return panelW_; }
  uint16_t getDisplayHeight() const { return panelH_; }
  uint16_t getDisplayWidthBytes() const { return panelWB_; }
  uint32_t getBufferSize() const { return static_cast<uint32_t>(panelWB_) * panelH_; }
  const char* controllerName() const { return "android"; }
  const char* panelName() const { return "AMOLED-scaled"; }

  // Android host hooks (not part of the firmware HAL).
  using PresentCallback = void (*)(void* ctx);
  static void setPresentCallback(PresentCallback cb, void* ctx);
  // Number of times the framebuffer was pushed to the screen since boot.
  static uint32_t presentCount();

 private:
  uint8_t* frameBuffer_ = nullptr;
  uint8_t* bwBase_ = nullptr;  // BW base of the current grayscale overlay
  uint8_t* lsb_ = nullptr;     // LSB mask plane
  uint8_t* msb_ = nullptr;     // MSB mask plane
  uint8_t* gray16_ = nullptr;  // packed 4-bit frame of the 16-level UI
  uint16_t panelW_ = DISPLAY_WIDTH;
  uint16_t panelH_ = DISPLAY_HEIGHT;
  uint16_t panelWB_ = DISPLAY_WIDTH_BYTES;
  bool grayActive_ = false;    // last presentation was a grayscale composite
  bool gray16Active_ = false;  // last presentation was a 16-level frame
  uint8_t hostOrientation_ = 0;
  bool inverted_ = false;
  bool lent_ = false;
};

extern HalDisplay display;
