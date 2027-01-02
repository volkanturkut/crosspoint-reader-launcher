#include <HalDisplay.h>

#include <atomic>
#include <cstring>
#include <mutex>

HalDisplay display;

static HalDisplay::PresentCallback g_presentCb = nullptr;
static void* g_presentCtx = nullptr;
static std::atomic<uint32_t> g_presentCount{0};
static std::mutex g_presentMutex;

void HalDisplay::setPresentCallback(PresentCallback cb, void* ctx) {
  std::lock_guard<std::mutex> lock(g_presentMutex);
  g_presentCb = cb;
  g_presentCtx = ctx;
}

uint32_t HalDisplay::presentCount() { return g_presentCount.load(); }

void HalDisplay::configure(const uint16_t landscapeWidth, const uint16_t landscapeHeight) {
  if (landscapeWidth == panelW_ && landscapeHeight == panelH_ && frameBuffer_) return;
  const size_t bufBytes = static_cast<size_t>(landscapeWidth / 8) * landscapeHeight;
  delete[] frameBuffer_;
  delete[] bwBase_;
  delete[] lsb_;
  delete[] msb_;
  delete[] gray16_;
  panelW_ = landscapeWidth;
  panelH_ = landscapeHeight;
  panelWB_ = landscapeWidth / 8;
  frameBuffer_ = new uint8_t[bufBytes];
  bwBase_ = new uint8_t[bufBytes];
  lsb_ = new uint8_t[bufBytes];
  msb_ = new uint8_t[bufBytes];
  gray16_ = new uint8_t[static_cast<size_t>(landscapeWidth) * landscapeHeight / 2];
  std::memset(frameBuffer_, 0xFF, bufBytes);
  std::memset(bwBase_, 0xFF, bufBytes);
  std::memset(lsb_, 0xFF, bufBytes);
  std::memset(msb_, 0xFF, bufBytes);
  std::memset(gray16_, 0xFF, static_cast<size_t>(landscapeWidth) * landscapeHeight / 2);
}

HalDisplay::HalDisplay() { configure(DISPLAY_WIDTH, DISPLAY_HEIGHT); }

HalDisplay::~HalDisplay() {
  delete[] frameBuffer_;
  delete[] bwBase_;
  delete[] lsb_;
  delete[] msb_;
  delete[] gray16_;
  frameBuffer_ = bwBase_ = lsb_ = msb_ = gray16_ = nullptr;
}

void HalDisplay::begin(bool) {
  if (!frameBuffer_) configure(panelW_, panelH_);
  std::memset(frameBuffer_, 0xFF, getBufferSize());
  grayActive_ = false;
  gray16Active_ = false;
  lent_ = false;
}

void HalDisplay::clearScreen(uint8_t color) const {
  if (frameBuffer_) std::memset(frameBuffer_, color, getBufferSize());
}

void HalDisplay::drawImage(const uint8_t* imageData, uint16_t x, uint16_t y, uint16_t w, uint16_t h,
                           bool) const {
  if (!frameBuffer_ || !imageData) return;
  const uint16_t srcBytes = (w + 7) / 8;
  for (uint16_t row = 0; row < h; row++) {
    const uint16_t dy = y + row;
    if (dy >= panelH_) break;
    for (uint16_t col = 0; col < w; col++) {
      const uint16_t dx = x + col;
      if (dx >= panelW_) break;
      const uint8_t src = imageData[row * srcBytes + col / 8];
      const bool isBlack = (src >> (7 - (col & 7))) & 1;
      uint8_t& dst = frameBuffer_[dy * panelWB_ + dx / 8];
      const uint8_t mask = static_cast<uint8_t>(0x80 >> (dx & 7));
      if (isBlack)
        dst &= static_cast<uint8_t>(~mask);  // 0 = ink
      else
        dst |= mask;
    }
  }
}

namespace {
void present() {
  g_presentCount.fetch_add(1);
  HalDisplay::PresentCallback cb;
  void* ctx;
  {
    std::lock_guard<std::mutex> lock(g_presentMutex);
    cb = g_presentCb;
    ctx = g_presentCtx;
  }
  if (cb) cb(ctx);
}
}  // namespace

void HalDisplay::displayBuffer(RefreshMode, bool) {
  // A BW frame becomes the base for any grayscale overlay that follows; the
  // previous composite is no longer what the panel shows.
  if (frameBuffer_ && bwBase_) std::memcpy(bwBase_, frameBuffer_, getBufferSize());
  grayActive_ = false;
  gray16Active_ = false;
  present();
}

void HalDisplay::displayWindow(uint16_t, uint16_t, uint16_t, uint16_t, bool) { displayBuffer(); }
void HalDisplay::displayBufferAsync(RefreshMode) { displayBuffer(); }
void HalDisplay::waitRefreshComplete() {}

// ---- grayscale overlay -------------------------------------------------------
// GfxRenderer's overlay planes (see grayPlanePixel()): in the LSB plane a pixel
// is set for the dark level, in the MSB plane for dark or light.
// (LSB, MSB) = 11 dark, 01 light, 00 = take black/white from the BW base.

HalDisplay::GrayscaleCapabilities HalDisplay::grayscaleCapabilities(GrayscaleMode mode) const {
  if (mode != GrayscaleMode::Overlay) return {};  // no hardware absolute-plane waveform
  GrayscaleCapabilities caps;
  caps.encoding = GrayscaleEncoding::OverlayMasks;
  caps.base = GrayscaleBase::Separate;
  caps.stripUploads = true;  // writeGrayscalePlaneStrip() fills the mask planes
  caps.asyncBase = false;
  caps.stagingWhileBusy = false;
  return caps;
}

void HalDisplay::copyGrayscaleLsbBuffers(const uint8_t* lsb) {
  if (lsb && lsb_) std::memcpy(lsb_, lsb, getBufferSize());
}

void HalDisplay::copyGrayscaleMsbBuffers(const uint8_t* msb) {
  if (msb && msb_) std::memcpy(msb_, msb, getBufferSize());
}

void HalDisplay::writeGrayscalePlaneStrip(const bool lsbPlane, const uint8_t* data, const uint16_t yStart,
                                          const uint16_t numRows) {
  uint8_t* plane = lsbPlane ? lsb_ : msb_;
  if (!plane || !data) return;
  if (static_cast<uint32_t>(yStart) + numRows > panelH_) return;
  std::memcpy(plane + static_cast<size_t>(yStart) * panelWB_, data, static_cast<size_t>(numRows) * panelWB_);
}

void HalDisplay::cleanupGrayscaleBuffers(const uint8_t*) {
  // The composite stays on screen until the next displayBuffer(); nothing to free.
}

void HalDisplay::displayGrayBuffer(bool) {
  grayActive_ = true;
  gray16Active_ = false;
  present();
}

bool HalDisplay::displayGray16Image(const uint8_t* levels, bool) {
  if (!levels || !gray16_) return false;
  const size_t bytes = static_cast<size_t>(panelW_) * panelH_ / 2;
  // FreeInkDisplay: "Under setInverted(true) the panel shows the complement of
  // each level" (FreeInkDisplay.h). The 16-level UI frames are therefore
  // stored complemented for night mode; the host only maps level -> shade.
  if (inverted_) {
    for (size_t i = 0; i < bytes; i++) gray16_[i] = static_cast<uint8_t>(levels[i] ^ 0xFF);
  } else {
    std::memcpy(gray16_, levels, bytes);
  }
  gray16Active_ = true;
  grayActive_ = false;
  present();
  return true;
}

bool HalDisplay::displayGray16ImageAsync(const uint8_t* levels, bool fast) { return displayGray16Image(levels, fast); }

uint8_t* HalDisplay::lendFrameBufferStorage(uint32_t* sizeOut) {
  if (lent_) return nullptr;
  lent_ = true;
  if (sizeOut) *sizeOut = getBufferSize();
  return frameBuffer_;
}

void HalDisplay::returnFrameBufferStorage() {
  if (!lent_) return;
  lent_ = false;
  if (frameBuffer_) std::memset(frameBuffer_, 0xFF, getBufferSize());
}
