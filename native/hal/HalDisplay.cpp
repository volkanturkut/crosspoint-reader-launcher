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

HalDisplay::HalDisplay() {
  frameBuffer_ = new uint8_t[BUFFER_SIZE];
  bwBase_ = new uint8_t[BUFFER_SIZE];
  lsb_ = new uint8_t[BUFFER_SIZE];
  msb_ = new uint8_t[BUFFER_SIZE];
  std::memset(frameBuffer_, 0xFF, BUFFER_SIZE);
  std::memset(bwBase_, 0xFF, BUFFER_SIZE);
  std::memset(lsb_, 0xFF, BUFFER_SIZE);
  std::memset(msb_, 0xFF, BUFFER_SIZE);
}

HalDisplay::~HalDisplay() {
  delete[] frameBuffer_;
  delete[] bwBase_;
  delete[] lsb_;
  delete[] msb_;
  frameBuffer_ = bwBase_ = lsb_ = msb_ = nullptr;
}

void HalDisplay::begin(bool) {
  if (!frameBuffer_) frameBuffer_ = new uint8_t[BUFFER_SIZE];
  std::memset(frameBuffer_, 0xFF, BUFFER_SIZE);
  grayActive_ = false;
  lent_ = false;
}

void HalDisplay::clearScreen(uint8_t color) const {
  if (frameBuffer_) std::memset(frameBuffer_, color, BUFFER_SIZE);
}

void HalDisplay::drawImage(const uint8_t* imageData, uint16_t x, uint16_t y, uint16_t w, uint16_t h,
                           bool) const {
  if (!frameBuffer_ || !imageData) return;
  const uint16_t srcBytes = (w + 7) / 8;
  for (uint16_t row = 0; row < h; row++) {
    const uint16_t dy = y + row;
    if (dy >= DISPLAY_HEIGHT) break;
    for (uint16_t col = 0; col < w; col++) {
      const uint16_t dx = x + col;
      if (dx >= DISPLAY_WIDTH) break;
      const uint8_t src = imageData[row * srcBytes + col / 8];
      const bool black = (src >> (7 - (col & 7))) & 1;
      uint8_t& dst = frameBuffer_[dy * DISPLAY_WIDTH_BYTES + dx / 8];
      const uint8_t mask = static_cast<uint8_t>(0x80 >> (dx & 7));
      if (black)
        dst &= static_cast<uint8_t>(~mask);  // 0 = ink
      else
        dst |= mask;
    }
  }
}

void HalDisplay::displayBuffer(RefreshMode, bool) {
  // A BW frame becomes the base for any grayscale overlay that follows; the
  // previous composite is no longer what the panel shows.
  if (frameBuffer_ && bwBase_) std::memcpy(bwBase_, frameBuffer_, BUFFER_SIZE);
  grayActive_ = false;
  g_presentCount.fetch_add(1);
  PresentCallback cb;
  void* ctx;
  {
    std::lock_guard<std::mutex> lock(g_presentMutex);
    cb = g_presentCb;
    ctx = g_presentCtx;
  }
  if (cb) cb(ctx);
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
  caps.stripUploads = false;  // full-frame planes via copyGrayscale*Buffers
  caps.asyncBase = false;
  caps.stagingWhileBusy = false;
  return caps;
}

void HalDisplay::copyGrayscaleLsbBuffers(const uint8_t* lsb) {
  if (lsb && lsb_) std::memcpy(lsb_, lsb, BUFFER_SIZE);
}

void HalDisplay::copyGrayscaleMsbBuffers(const uint8_t* msb) {
  if (msb && msb_) std::memcpy(msb_, msb, BUFFER_SIZE);
}

void HalDisplay::cleanupGrayscaleBuffers(const uint8_t*) {
  // The composite stays on screen until the next displayBuffer(); nothing to free.
}

void HalDisplay::displayGrayBuffer(bool) {
  grayActive_ = true;
  g_presentCount.fetch_add(1);
  PresentCallback cb;
  void* ctx;
  {
    std::lock_guard<std::mutex> lock(g_presentMutex);
    cb = g_presentCb;
    ctx = g_presentCtx;
  }
  if (cb) cb(ctx);
}

uint8_t* HalDisplay::lendFrameBufferStorage(uint32_t* sizeOut) {
  if (lent_) return nullptr;
  lent_ = true;
  if (sizeOut) *sizeOut = BUFFER_SIZE;
  return frameBuffer_;
}

void HalDisplay::returnFrameBufferStorage() {
  if (!lent_) return;
  lent_ = false;
  if (frameBuffer_) std::memset(frameBuffer_, 0xFF, BUFFER_SIZE);
}
