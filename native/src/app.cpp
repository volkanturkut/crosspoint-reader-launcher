// CrossPoint Reader for Android: host entry point.
//
// The Android activity (MainActivity / NativeBridge) calls into this file. It
// boots the *upstream firmware* itself: the same ActivityManager, HomeActivity,
// LibraryListActivity, FileBrowserActivity, EpubReaderActivity, settings
// screens, themes and components that run on the ESP32 devices. Everything on
// screen is rendered by CrossPoint's GfxRenderer into the 800x480 framebuffer
// exposed by HalDisplay; the Java side displays it rotated and scaled.
//
// This file only replaces upstream src/main.cpp (the ESP32 setup()/loop()),
// supplying the Arduino-style globals the firmware expects (renderer,
// mappedInputManager, activityManager, sdFontSystem, ...), the silent-restart
// hooks (a no-op on Android: there is no RTC-surviving reboot) and the JNI
// bridge for keys, touch and frames.
#include <Activity.h>
#include <ActivityManager.h>
#include <ApkInstall.h>
#include <StorageBridgeNative.h>
#include <BlePageTurner.h>
#include <CrossPointSettings.h>
#include <CrossPointState.h>
#include <EpdFont.h>
#include <EpdFontFamily.h>
#include <FontCacheManager.h>
#include <FontDecompressor.h>
#include <GfxRenderer.h>
#include <HalClock.h>
#include <HalDisplay.h>
#include <HalFrontlight.h>
#include <HalGPIO.h>
#include <HalPowerManager.h>
#include <HalStorage.h>
#include <HalSystem.h>
#include <HalTiltSensor.h>
#include <I18n.h>
#include <KOReaderCredentialStore.h>
#include <LcpPassphraseStore.h>
#include <Logging.h>
#include <MappedInputManager.h>
#include <OpdsServerStore.h>
#include <OpdsTokenStore.h>
#include <RecentBooksStore.h>
#include <SdCardFontSystem.h>
#include <SilentRestart.h>
#include <TrustedTime.h>
#include <MultiTouchGestureMath.h>
#include <WiFi.h>
#include <WifiCredentialStore.h>
#include "components/UITheme.h"
#include "fontIds.h"
#include "util/ButtonNavigator.h"
#include "util/PluginEvents.h"
#include "util/RemoteButtonInput.h"
#include "util/Timezones.h"

#include <builtinFonts/all.h>

#include <android/bitmap.h>
#include <android/log.h>
#include <jni.h>

#include <atomic>
#include <chrono>
#include <climits>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

// ---------------------------------------------------------------- firmware globals
// (normally defined in upstream src/main.cpp)
GfxRenderer renderer(display);
MappedInputManager mappedInputManager(gpio, renderer);
ActivityManager activityManager(renderer, mappedInputManager);
FontDecompressor fontDecompressor;
SdCardFontSystem sdFontSystem;
FontCacheManager fontCacheManager(renderer.getFontMap(), renderer.getSdCardFonts(), renderer.getTtfFonts());

// Built-in fonts, created exactly as upstream main.cpp does.
EpdFont notosans12RegularFont(&notosans_12_regular);
EpdFont notosans12BoldFont(&notosans_12_bold);
EpdFont notosans12ItalicFont(&notosans_12_italic);
EpdFont notosans12BoldItalicFont(&notosans_12_bolditalic);
EpdFontFamily notosans12FontFamily(12, &notosans12RegularFont, &notosans12BoldFont, &notosans12ItalicFont,
                                   &notosans12BoldItalicFont);
EpdFont notosans14RegularFont(&notosans_14_regular);
EpdFont notosans14BoldFont(&notosans_14_bold);
EpdFont notosans14ItalicFont(&notosans_14_italic);
EpdFont notosans14BoldItalicFont(&notosans_14_bolditalic);
EpdFontFamily notosans14FontFamily(14, &notosans14RegularFont, &notosans14BoldFont, &notosans14ItalicFont,
                                   &notosans14BoldItalicFont);
EpdFont notosans16RegularFont(&notosans_16_regular);
EpdFont notosans16BoldFont(&notosans_16_bold);
EpdFont notosans16ItalicFont(&notosans_16_italic);
EpdFont notosans16BoldItalicFont(&notosans_16_bolditalic);
EpdFontFamily notosans16FontFamily(16, &notosans16RegularFont, &notosans16BoldFont, &notosans16ItalicFont,
                                   &notosans16BoldItalicFont);
EpdFont notosans18RegularFont(&notosans_18_regular);
EpdFont notosans18BoldFont(&notosans_18_bold);
EpdFont notosans18ItalicFont(&notosans_18_italic);
EpdFont notosans18BoldItalicFont(&notosans_18_bolditalic);
EpdFontFamily notosans18FontFamily(18, &notosans18RegularFont, &notosans18BoldFont, &notosans18ItalicFont,
                                   &notosans18BoldItalicFont);

EpdFont smallFont(&ubuntu_8_regular);
EpdFontFamily smallFontFamily(8, &smallFont);
EpdFont ui10RegularFont(&ubuntu_10_regular);
EpdFont ui10BoldFont(&ubuntu_10_bold);
EpdFontFamily ui10FontFamily(10, &ui10RegularFont, &ui10BoldFont);
EpdFont ui12RegularFont(&ubuntu_12_regular);
EpdFont ui12BoldFont(&ubuntu_12_bold);
EpdFontFamily ui12FontFamily(12, &ui12RegularFont, &ui12BoldFont);

// ---------------------------------------------------------------- upstream hooks
// Upstream activities call these helpers from src/main.cpp. On Android there
// is no ESP.restart() that preserves RTC memory, so a "silent restart" simply
// returns to Home.

void silentRestart() { activityManager.goHome(); }
void silentRestartToReader() { activityManager.goHome(); }
void silentRestartToSettings() { activityManager.goHome(HomeMenuItem::SETTINGS_MENU); }
void silentRestartToJoinNetwork() {}
void restartToHomeAfterStorageHandoff() { activityManager.goHome(); }

// ---------------------------------------------------------------- Bluetooth page turner host
// The Android build compiles the no-radio backend (NoRadio.cpp): the module is
// inert, but the firmware still calls begin()/tick() each pass.
namespace {
namespace pt {
bleturner::Heap heap() {
  const auto h = HalMemory::getInternalHeap();
  return {h.freeBytes, h.largestBlockBytes};
}
// Font caches are ordinary heap here (no PSRAM segmentation), so there is
// nothing the radio needs freed before its "stack" comes up.
bool releaseCaches() { return true; }
bool deliver(bleturner::Action action) {
  switch (action) {
    case bleturner::Action::NextPage: return activityManager.remoteTurn(true, false);
    case bleturner::Action::PrevPage: return activityManager.remoteTurn(false, false);
    case bleturner::Action::NextChapter: return activityManager.remoteTurn(true, true);
    case bleturner::Action::PrevChapter: return activityManager.remoteTurn(false, true);
    case bleturner::Action::Confirm: return activityManager.remoteClick(RemoteButton::Confirm);
    case bleturner::Action::Back: return activityManager.remoteClick(RemoteButton::Back);
    case bleturner::Action::ReaderMenu: return activityManager.remoteShortcut(true);
    case bleturner::Action::SaveQuote: return activityManager.remoteShortcut(false);
    default: return false;
  }
}
bool yieldForRadio() { return true; }
bool fileTransferActive() { return false; }
void restartIntoBook() {}
void holdFullSpeed(bool) {}
void log(bool error, const char* format, va_list args) {
  char line[200];
  std::vsnprintf(line, sizeof(line), format, args);
  __android_log_print(error ? ANDROID_LOG_ERROR : ANDROID_LOG_INFO, "CrossPointBLE", "%s", line);
}
const bleturner::Host host{heap, releaseCaches, deliver, yieldForRadio, fileTransferActive,
                           restartIntoBook, holdFullSpeed, log, nullptr};
}  // namespace pt
}  // namespace

// ---------------------------------------------------------------- host state
void setFreeRtosTrace(bool on);
// hal/HalPowerManager.cpp: battery percentage reported by the Android host.
void setAndroidBatteryPercent(int percent);
// src/wifi_bridge.cpp: JavaVM and JNI hooks for WifiBridge.java.
void setWifiBridgeVm(JavaVM* vm);
void initWifiBridgeJni(JNIEnv* env);
// src/secure_client_android.cpp: JavaVM and JNI hooks for TlsBridge.java.
void setTlsBridgeVm(JavaVM* vm);
void initTlsBridgeJni(JNIEnv* env);
// hal/HalTiltSensor.cpp: JavaVM and JNI hooks for ImuBridge.java (gyroscope).
void setImuBridgeVm(JavaVM* vm);
void initImuBridgeJni(JNIEnv* env);
// hal/HalFrontlight.cpp: JavaVM and JNI hooks for BrightnessBridge.java.
void setBrightnessBridgeVm(void* vm);
void initBrightnessBridgeJni(void* env);
// hal/HalHaptics.cpp: JavaVM and JNI hooks for HapticBridge.java (vibrator).
void setHapticBridgeVm(void* vm);
void initHapticBridgeJni(void* env);
// src/ble_radio_android.cpp: JavaVM and JNI hooks for BleBridge.java (BLE page turner).
namespace bleturner {
namespace port {
void setBleBridgeVm(JavaVM* vm);
void initBleBridgeJni(JNIEnv* env);
}  // namespace port
}  // namespace bleturner
// src/content_crypto_android.cpp: JavaVM and JNI hooks for CryptoBridge.java (LCP).
namespace freeink {
namespace content {
void setCryptoBridgeVm(void* vm);
void initCryptoBridgeJni(void* env);
}  // namespace content
}  // namespace freeink

namespace {

std::atomic<bool> g_running{false};
std::atomic<bool> g_homeRequested{false};
// The phone's standard UTC offset in minutes (TimeZone.getDefault().getRawOffset()),
// pushed from NativeBridge.start(). Used once to pick the firmware's timezone
// table entry when the user has never chosen one (clockTimezone == 255).
std::atomic<int> g_androidUtcOffsetMinutes{INT32_MIN};
std::thread appThread;
std::string g_root;

struct PendingKey {
  uint8_t key;  // NativeBridge key ids
  bool down;
};
std::mutex g_inputMutex;
std::deque<PendingKey> g_keys;

// NativeBridge key ids (keep in sync with NativeBridge.java)
enum AndroidKey : uint8_t {
  AKEY_HOME = 0,
  AKEY_BACK = 1,
  AKEY_CONFIRM = 2,
  AKEY_LEFT = 3,
  AKEY_RIGHT = 4,
  AKEY_UP = 5,
  AKEY_DOWN = 6,
  AKEY_POWER = 7,
  AKEY_PAGE_PREV = 8,
  AKEY_PAGE_NEXT = 9,
};

// ---------------------------------------------------------------- JNI frame push
JavaVM* g_vm = nullptr;
jclass g_activityClass = nullptr;
jmethodID g_postFrameReady = nullptr;
jmethodID g_setKeepAwake = nullptr;

// Android display state (ACTION_SCREEN_OFF / ACTION_SCREEN_ON).
std::atomic<bool> g_screenOn{true};
std::atomic<bool> g_wakeRequested{false};

void callStaticVoid(jmethodID mid) {
  if (!g_vm || !g_activityClass || !mid) return;
  JNIEnv* env = nullptr;
  bool detach = false;
  if (g_vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) != JNI_OK) {
    if (g_vm->AttachCurrentThread(&env, nullptr) != JNI_OK) return;
    detach = true;
  }
  env->CallStaticVoidMethod(g_activityClass, mid);
  if (env->ExceptionCheck()) env->ExceptionClear();
  if (detach) g_vm->DetachCurrentThread();
}

// MainActivity.setKeepAwakeStatic(boolean): keeps the phone screen on while the
// firmware is awake; false lets Android's display timeout turn the panel off.
// firmware is awake; false lets Android's display timeout turn the panel off.
void setHostKeepAwake(const bool on) {
  if (!g_vm || !g_activityClass || !g_setKeepAwake) return;
  JNIEnv* env = nullptr;
  bool detach = false;
  if (g_vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) != JNI_OK) {
    if (g_vm->AttachCurrentThread(&env, nullptr) != JNI_OK) return;
    detach = true;
  }
  env->CallStaticVoidMethod(g_activityClass, g_setKeepAwake, on ? JNI_TRUE : JNI_FALSE);
  if (env->ExceptionCheck()) env->ExceptionClear();
  if (detach) g_vm->DetachCurrentThread();
}

void notifyHostFrameReady() { callStaticVoid(g_postFrameReady); }

// ---------------------------------------------------------------- firmware setup / loop
void setupDisplayAndFonts(bool seamless) {
  display.begin(seamless);
  renderer.begin();
  activityManager.begin();
  if (!fontDecompressor.init()) LOG_ERR("MAIN", "Font decompressor init failed");
  fontCacheManager.setFontDecompressor(&fontDecompressor);
  renderer.setFontCacheManager(&fontCacheManager);
  renderer.insertFont(NOTOSANS_12_FONT_ID, notosans12FontFamily);
  renderer.insertFont(NOTOSANS_14_FONT_ID, notosans14FontFamily);
  renderer.insertFont(NOTOSANS_16_FONT_ID, notosans16FontFamily);
  renderer.insertFont(NOTOSANS_18_FONT_ID, notosans18FontFamily);
  renderer.insertFont(UI_10_FONT_ID, ui10FontFamily);
  renderer.insertFont(UI_12_FONT_ID, ui12FontFamily);
  renderer.insertFont(SMALL_FONT_ID, smallFontFamily);
  sdFontSystem.begin(renderer, smallFontFamily, ui10FontFamily, ui12FontFamily);
  LOG_DBG("MAIN", "Fonts setup");
}

// Boot sequence mirroring upstream setup() for the parts that apply on Android.
void firmwareSetup() {
  Serial.begin(115200);
  HalSystem::begin();
  gpio.begin();
  powerManager.begin();
  halTiltSensor.begin();
  halClock.begin();

  if (!Storage.begin()) {
    LOG_ERR("MAIN", "storage initialization failed");
    return;
  }
  APP_STATE.loadFromFile();
  // Touch build default (upstream main.cpp does the same): the reader menu
  // starts as the toolbar overlay; a saved user choice still wins below.
  if (gpio.hasTouch()) {
    SETTINGS.readerMenuStyle = CrossPointSettings::READER_MENU_TOOLBAR;
  }
  SETTINGS.loadFromFile();
#if CROSSPOINT_ANDROID
  // First start on Android: the phone already knows its timezone (the firmware
  // default is UTC). Map the phone's standard UTC offset to the closest named
  // entry in the timezone table once, so the header clock shows local time.
  {
    const int offMin = g_androidUtcOffsetMinutes.load();
    if (SETTINGS.clockTimezone == 255 && offMin != INT32_MIN) {
      const int q = static_cast<int>((offMin >= 0 ? offMin + 7 : offMin - 7) / 15);
      const TimezoneInfo* tbl = timezones::table();
      bool found = false;
      size_t pick = 0;
      for (size_t i = 0; i < timezones::count(); i++) {
        if (tbl[i].stdOffsetQ != q) continue;
        if (strncmp(tbl[i].name, "UTC", 3) != 0) {
          pick = i;
          found = true;
          break;
        }
        if (!found) {  // fixed-offset fallback
          pick = i;
          found = true;
        }
      }
      if (found) {
        SETTINGS.clockTimezone = static_cast<uint8_t>(pick);
        SETTINGS.saveToFile();
        LOG_INF("CLK", "Android timezone default -> %s (%d min)", tbl[pick].name, offMin);
      }
    }
  }
#endif
  timezones::applyToClock();
  RECENT_BOOKS.loadFromFile();
  I18N.setLanguage(static_cast<Language>(SETTINGS.language));
  KOREADER_STORE.loadFromFile();
  OPDS_STORE.loadFromFile();
  OPDS_TOKENS.loadFromFile();
  LCP_PASSPHRASES.loadFromFile();
  UITheme::getInstance().reload();
  ButtonNavigator::setMappedInputManager(mappedInputManager);
  pluginevents::refreshSubscriptions();
  trustedtime::init();
  bleturner::begin(pt::host, SETTINGS.ble);
  Frontlight.begin(SETTINGS.frontlightBrightness, SETTINGS.frontlightWarmth, SETTINGS.frontlightOn != 0);
  LOG_DBG("MAIN", "Starting CrossPoint version " CROSSPOINT_VERSION);

  setupDisplayAndFonts(false);

  // Same landing logic as upstream: resume an interrupted reader session when
  // the saved state asks for it, otherwise show Home.
  if (!APP_STATE.openEpubPath.empty() && APP_STATE.lastSleepFromReader &&
      APP_STATE.readerActivityLoadCount == 0) {
    const auto path = APP_STATE.openEpubPath;
    APP_STATE.openEpubPath = "";
    APP_STATE.readerActivityLoadCount++;
    APP_STATE.saveToFile();
    activityManager.goToReader(path, false);
  } else {
    activityManager.goHome(HomeMenuItem::NONE, false);
  }
}

// Turns Android key events into the X4's physical buttons. Touch MotionEvents
// go straight into HalGPIO::postTouch from JNI (see nativeTouch).
void drainAndroidInput() {
  if (g_homeRequested.exchange(false)) {
    activityManager.goHome();
  }
  std::deque<PendingKey> keys;
  {
    std::lock_guard<std::mutex> lock(g_inputMutex);
    keys.swap(g_keys);
  }
  // Keys become the X4's physical buttons: Up/Down are both the Home list
  // navigation and the reader's previous/next page keys (sideButtonLayout
  // PREV_NEXT: PageBack=BTN_UP, PageForward=BTN_DOWN), so the phone's volume
  // keys drive lists and page turns without any reader-specific code here.
  for (const auto& k : keys) {
    switch (k.key) {
      case AKEY_HOME:
        // Handled through g_homeRequested (MainActivity's HOME intent sets it).
        break;
      case AKEY_BACK: gpio.postButton(HalGPIO::BTN_BACK, k.down); break;
      case AKEY_CONFIRM: gpio.postButton(HalGPIO::BTN_CONFIRM, k.down); break;
      case AKEY_LEFT: gpio.postButton(HalGPIO::BTN_LEFT, k.down); break;
      case AKEY_RIGHT: gpio.postButton(HalGPIO::BTN_RIGHT, k.down); break;
      case AKEY_UP: gpio.postButton(HalGPIO::BTN_UP, k.down); break;
      case AKEY_DOWN: gpio.postButton(HalGPIO::BTN_DOWN, k.down); break;
      case AKEY_POWER: gpio.postButton(HalGPIO::BTN_POWER, k.down); break;
      case AKEY_PAGE_PREV: gpio.postButton(HalGPIO::BTN_UP, k.down); break;
      case AKEY_PAGE_NEXT: gpio.postButton(HalGPIO::BTN_DOWN, k.down); break;
      default: break;
    }
  }
}

// Sleep: mirrors upstream main.cpp's timeout. While the phone display is off
// the firmware loop idles; the sleep timeout renders the firmware's sleep
// screen and lets Android's own display timeout turn the panel off.
unsigned long g_lastActivityMs = 0;
bool g_sleepScreenShown = false;

void wakeFromScreenOff() {
  g_sleepScreenShown = false;
  g_lastActivityMs = millis();
  setHostKeepAwake(true);
  // Show Home again; the reader saves progress continuously.
  activityManager.goHome(HomeMenuItem::NONE, false);
  LOG_INF("SLP", "Woke up from screen off");
}

void firmwareLoopOnce() {
  if (!g_screenOn.load()) {
    if (g_wakeRequested.exchange(false)) {
      g_screenOn = true;
      wakeFromScreenOff();
    } else {
      delay(100);
      return;
    }
  }
  gpio.setSharedConfirmPowerShortPressEmitsPower(SETTINGS.shortPwrBtn == CrossPointSettings::SHORT_PWRBTN::SLEEP);
  // mappedInputManager.update() polls the input HAL and resets per-frame state,
  // so key events are posted before it; touch events are already queued in the
  // HAL from the Android UI thread.
  drainAndroidInput();
  mappedInputManager.update();
  // Any physical/touch activity (or a screen change that is not the sleep
  // screen itself) resets the sleep timer and re-arms keep-awake.
  static uint32_t lastVisit = 0;
  const bool userInput = gpio.wasAnyPressed() || gpio.wasAnyReleased() || gpio.wasTouchActivity();
  const uint32_t visit = activityManager.visit();
  const bool visitChanged = visit != lastVisit;
  lastVisit = visit;
  if (userInput || (visitChanged && !g_sleepScreenShown)) {
    g_lastActivityMs = millis();
    if (g_sleepScreenShown) {
      g_sleepScreenShown = false;
      setHostKeepAwake(true);
      // Touching the sleep screen wakes the reader (a real device wakes on its
      // power button; here any contact leaves the sleep screen for Home).
      if (userInput) activityManager.goHome(HomeMenuItem::NONE, false);
    }
  }
  const unsigned long sleepTimeoutMs = SETTINGS.getSleepTimeoutMs();
  if (!g_sleepScreenShown && sleepTimeoutMs > 0 && millis() - g_lastActivityMs >= sleepTimeoutMs &&
      !activityManager.preventAutoSleep()) {
    LOG_INF("SLP", "Auto-sleep after %lu ms of inactivity", sleepTimeoutMs);
    g_sleepScreenShown = true;
    g_lastActivityMs = millis();
    activityManager.goToSleep(true);  // renders the firmware sleep screen (cover / last page)
    setHostKeepAwake(false);          // Android's display timeout turns the screen off
  }
  // Bluetooth page turner (same scene as upstream main.cpp's loop): the radio
  // starts only while a book is in front and its page has been painted.
  bleturner::Scene scene{};
  const bool homeShown = activityManager.isForegroundHomeShown();
  const bool remoteContext = activityManager.isRemoteReaderContext();
  scene.where = remoteContext ? bleturner::Where::Reader
                : homeShown   ? bleturner::Where::Home
                              : bleturner::Where::Elsewhere;
  scene.visit = activityManager.visit();
  scene.pageShown = homeShown || remoteContext;
  scene.storageBusy = activityManager.requiresExclusiveStorageLoop();
  scene.wifiOn = WiFi.getMode() != WIFI_MODE_NULL;
  scene.sleeping = g_sleepScreenShown;
  const bool remoteActed = bleturner::tick(scene);
  if (remoteActed) g_lastActivityMs = millis();  // a remote press counts as user activity
  renderer.setFadingFix(SETTINGS.fadingFix && CrossPointSettings::fadingFixSupported());
  // Tilt page turn (same call as upstream main.cpp's loop): the upstream
  // state machine polls the phone gyroscope only while tilt is enabled and a
  // reader is open; the reader consumes the events through ReaderUtils.
  halTiltSensor.update(SETTINGS.tiltPageTurn, SETTINGS.orientation, activityManager.isReaderActivity());
  // Frontlight -> phone brightness + warmth: pick up changes that bypass the
  // firmware's own setters (web settings API, edge light swipes).
  Frontlight.sync();
  // Tell the host which logical orientation the firmware renders in, so
  // nativeCopyFrame/nativeTouch/frame size follow the reader's Orientation menu.
  display.setHostOrientation(static_cast<uint8_t>(renderer.getOrientation()));
  activityManager.loop();
  delay(10);
}

void appMain() {
  // Firmware paths ("/books/x.epub", "/.crosspoint/settings.json") map onto the
  // app's external files directory, visible over adb at
  // /storage/emulated/0/Android/data/com.crosspoint.reader/files.
  Storage.setRoot(g_root);
  Storage.begin();
  Storage.ensureDirectoryExists("/books");
  Storage.ensureDirectoryExists("/.crosspoint");
  // Side-loadable folders the firmware scans (fonts = .cpfont / .ttf / .otf,
  // dictionaries = .dic). Creating them at boot lets files be pushed with adb.
  Storage.ensureDirectoryExists("/fonts");
  Storage.ensureDirectoryExists("/dictionaries");
  // Every root the firmware scans: plugins (PluginLocations::ROOTS) and the
  // hidden dictionary store. Older builds left zero-byte files here; mkdirs()
  // heals those into directories.
  Storage.ensureDirectoryExists("/plugins");
  Storage.ensureDirectoryExists("/.plugins");
  Storage.ensureDirectoryExists("/.crosspoint/plugins");
  Storage.ensureDirectoryExists("/.dictionaries");
  LOG_INF("APP", "CrossPoint firmware on Android, storage root=%s", Storage.root().c_str());
  // Diagnostics: creating /.crosspoint/trace_locks turns on FreeRTOS blocking
  // primitive tracing (see freertos_shim.cpp).
  setFreeRtosTrace(Storage.exists("/.crosspoint/trace_locks"));

  HalDisplay::setPresentCallback([](void*) { notifyHostFrameReady(); }, nullptr);

  firmwareSetup();

  while (g_running.load()) {
    firmwareLoopOnce();
  }
}

}  // namespace

// ---------------------------------------------------------------- JNI
extern "C" {

JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM* vm, void*) {
  g_vm = vm;
  setWifiBridgeVm(vm);
  setTlsBridgeVm(vm);
  setImuBridgeVm(vm);
  setBrightnessBridgeVm(vm);
  setHapticBridgeVm(vm);
  apk_update::setApkBridgeVm(vm);
  storage_bridge::setStorageBridgeVm(vm);
  bleturner::port::setBleBridgeVm(vm);
  freeink::content::setCryptoBridgeVm(vm);
  JNIEnv* env = nullptr;
  if (vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) != JNI_OK) return JNI_ERR;
  initWifiBridgeJni(env);
  initTlsBridgeJni(env);
  initImuBridgeJni(env);
  initBrightnessBridgeJni(env);
  initHapticBridgeJni(env);
  apk_update::initApkBridgeJni(env);
  storage_bridge::initStorageBridgeJni(env);
  bleturner::port::initBleBridgeJni(env);
  freeink::content::initCryptoBridgeJni(env);
  jclass local = env->FindClass("com/crosspoint/reader/MainActivity");
  if (local) {
    g_activityClass = static_cast<jclass>(env->NewGlobalRef(local));
    env->DeleteLocalRef(local);
    g_postFrameReady = env->GetStaticMethodID(g_activityClass, "postFrameReadyStatic", "()V");
    if (env->ExceptionCheck()) env->ExceptionClear();
    g_setKeepAwake = env->GetStaticMethodID(g_activityClass, "setKeepAwakeStatic", "(Z)V");
    if (env->ExceptionCheck()) env->ExceptionClear();
  }
  return JNI_VERSION_1_6;
}

// Android display off/on: the loop stops rendering while off and wakes to Home.
JNIEXPORT void JNICALL Java_com_crosspoint_reader_NativeBridge_nativeSetScreenOn(JNIEnv*, jclass, jboolean on) {
  if (on) {
    g_wakeRequested = true;
  } else {
    g_screenOn = false;
  }
}

JNIEXPORT void JNICALL Java_com_crosspoint_reader_NativeBridge_nativeSetTimezoneOffsetMinutes(JNIEnv*, jclass,
                                                                                             jint minutes) {
  g_androidUtcOffsetMinutes = static_cast<int>(minutes);
}

JNIEXPORT jboolean JNICALL Java_com_crosspoint_reader_NativeBridge_nativeIsInverted(JNIEnv*, jclass) {
  return display.isInverted() ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL Java_com_crosspoint_reader_NativeBridge_nativeStart(JNIEnv* env, jclass, jstring filesDir,
                                                                               jstring) {
  if (g_running.load()) return JNI_TRUE;
  const char* root = env->GetStringUTFChars(filesDir, nullptr);
  g_root = root ? root : "";
  env->ReleaseStringUTFChars(filesDir, root);
  g_running = true;
  appThread = std::thread(appMain);
  return JNI_TRUE;
}

JNIEXPORT void JNICALL Java_com_crosspoint_reader_NativeBridge_nativeSetForeground(JNIEnv*, jclass, jboolean) {
  // The firmware keeps running while the activity is in the background; the
  // Java side simply stops sampling the framebuffer.
}

JNIEXPORT void JNICALL Java_com_crosspoint_reader_NativeBridge_nativePostKey(JNIEnv*, jclass, jint key, jboolean down) {
  {
    std::lock_guard<std::mutex> lock(g_inputMutex);
    g_keys.push_back({static_cast<uint8_t>(key), down == JNI_TRUE});
  }
  if (key == AKEY_HOME && down) g_homeRequested = true;
}

// Android MotionEvents are forwarded here with coordinates normalised on the
// logical frame the host shows (its size depends on the firmware orientation:
// portrait 480x984, landscape 984x480). This is the inverse of the mapping
// nativeCopyFrame uses and of GfxRenderer::tapToLogical(), per orientation:
//   0 Portrait:          phyX = 1 - ny, phyY = nx
//   2 PortraitInverted:  phyX = ny,     phyY = 1 - nx
//   1 LandscapeCW:       phyX = 1 - nx, phyY = 1 - ny
//   3 LandscapeCCW:      phyX = nx,     phyY = ny
JNIEXPORT void JNICALL Java_com_crosspoint_reader_NativeBridge_nativeTouch(JNIEnv*, jclass, jint action, jfloat nx,
                                                                          jfloat ny) {
  const float cx = nx < 0.0f ? 0.0f : (nx > 1.0f ? 1.0f : nx);
  const float cy = ny < 0.0f ? 0.0f : (ny > 1.0f ? 1.0f : ny);
  float px = cy;      // Portrait (0): phyX = ny, phyY = 1 - nx
  float py = 1.0f - cx;
  switch (display.hostOrientation()) {
    case 2: px = 1.0f - cy; py = cx; break;        // PortraitInverted: phyX = 1 - ny, phyY = nx
    case 1: px = 1.0f - cx; py = 1.0f - cy; break; // LandscapeCW: phyX = 1 - nx, phyY = 1 - ny
    case 3: px = cx; py = cy; break;               // LandscapeCCW: phyX = nx, phyY = ny
    default: break;
  }
  uint8_t a = HalGPIO::TOUCH_UP;
  switch (action) {
    case 0: a = HalGPIO::TOUCH_DOWN; break;
    case 1: a = HalGPIO::TOUCH_MOVE; break;
    case 2: a = HalGPIO::TOUCH_UP; break;
    default: a = HalGPIO::TOUCH_CANCEL; break;
  }
  gpio.postTouch(a, px, py);
}

// Two-finger pinch classified with the SDK's own gesture math (classifyPinch):
// the four points are the two contacts' start and end positions, normalised
// on the logical frame. Posted to HalGPIO as a one-shot pinch event; the
// reader's wasPinch() steps the font size up/down.
JNIEXPORT void JNICALL Java_com_crosspoint_reader_NativeBridge_nativePinch(JNIEnv*, jclass, jfloat s1x, jfloat s1y,
                                                                          jfloat s2x, jfloat s2y, jfloat e1x,
                                                                          jfloat e1y, jfloat e2x, jfloat e2y) {
  const float fw = static_cast<float>(renderer.getScreenWidth());
  const float fh = static_cast<float>(renderer.getScreenHeight());
  freeink::input_detail::GesturePoint a{static_cast<int32_t>(s1x * fw), static_cast<int32_t>(s1y * fh)};
  freeink::input_detail::GesturePoint b{static_cast<int32_t>(s2x * fw), static_cast<int32_t>(s2y * fh)};
  freeink::input_detail::GesturePoint c{static_cast<int32_t>(e1x * fw), static_cast<int32_t>(e1y * fh)};
  freeink::input_detail::GesturePoint d{static_cast<int32_t>(e2x * fw), static_cast<int32_t>(e2y * fh)};
  freeink::input_detail::PinchResult r;
  if (freeink::input_detail::classifyPinch(a, b, c, d, r)) {
    __android_log_print(ANDROID_LOG_INFO, "CrossPoint", "PINCH scale=%.3f center=(%d,%d)", r.scale, r.centerX,
                        r.centerY);
    gpio.postPinch(r.scale);
  } else {
    __android_log_print(ANDROID_LOG_DEBUG, "CrossPoint", "two-finger gesture not a pinch");
  }
}

// Debug builds only: inject a pinch scale directly (to test the reader's
// font-size step without touching the screen).
JNIEXPORT void JNICALL Java_com_crosspoint_reader_NativeBridge_nativePinchInject(JNIEnv*, jclass, jfloat scale) {
  __android_log_print(ANDROID_LOG_INFO, "CrossPoint", "PINCH injected scale=%.3f", scale);
  gpio.postPinch(scale);
}

JNIEXPORT void JNICALL Java_com_crosspoint_reader_NativeBridge_nativeRescan(JNIEnv*, jclass) {
  // Ask the library to pick up newly imported files on the next Home visit.
  g_homeRequested = true;
}

JNIEXPORT void JNICALL Java_com_crosspoint_reader_NativeBridge_nativeSetBattery(JNIEnv*, jclass, jint percent) {
  setAndroidBatteryPercent(static_cast<int>(percent));
}

namespace {
// RGB565 shades for the four panel gray levels (0 = black .. 255 = white).
constexpr uint16_t gray565(int level) {
  const int r5 = level * 31 / 255;
  const int g6 = level * 63 / 255;
  const int b5 = r5;
  return static_cast<uint16_t>((r5 << 11) | (g6 << 5) | b5);
}
constexpr uint16_t kShadeBlack = gray565(0);
constexpr uint16_t kShadeDark = gray565(96);
constexpr uint16_t kShadeLight = gray565(168);
constexpr uint16_t kShadeWhite = gray565(255);
}  // namespace

// The portrait frame the host shows is the physical landscape panel rotated 90
// degrees counter-clockwise: portrait width = panel height, portrait height =
// panel width. The panel itself is sized to the phone's aspect ratio at startup.
// Logical frame the host shows, per firmware orientation: portrait
// (Portrait / PortraitInverted) is panelH x panelW (480x984); landscape
// (LandscapeCW / LandscapeCCW) is panelW x panelH (984x480).
JNIEXPORT jint JNICALL Java_com_crosspoint_reader_NativeBridge_nativeFrameWidth(JNIEnv*, jclass) {
  const uint8_t o = display.hostOrientation();
  return (o == 1 || o == 3) ? display.getDisplayWidth() : display.getDisplayHeight();
}
JNIEXPORT jint JNICALL Java_com_crosspoint_reader_NativeBridge_nativeFrameHeight(JNIEnv*, jclass) {
  const uint8_t o = display.hostOrientation();
  return (o == 1 || o == 3) ? display.getDisplayHeight() : display.getDisplayWidth();
}
JNIEXPORT jint JNICALL Java_com_crosspoint_reader_NativeBridge_nativeFrameOrientation(JNIEnv*, jclass) {
  return display.hostOrientation();
}

// Sizes the logical panel to the phone screen: portrait logical width stays
// 480 (the firmware's layout width) and the height grows to the screen's
// aspect ratio, rounded up to a multiple of 8 so the physical landscape width
// is byte aligned. A7 (1080x2220) -> portrait 480x984, physical 984x480.
JNIEXPORT void JNICALL Java_com_crosspoint_reader_NativeBridge_nativeSetScreenMetrics(JNIEnv*, jclass, jint w,
                                                                                      jint h) {
  if (w <= 0 || h <= 0) return;
  if (h > w) {
    int portraitH = static_cast<int>((480.0 * h / w) + 0.5);
    portraitH = (portraitH + 4) / 8 * 8;
    if (portraitH < 480) portraitH = 480;
    if (portraitH > 2000) portraitH = 2000;
    display.configure(static_cast<uint16_t>(portraitH), 480);
  } else {
    // Landscape tablet: keep the 800x480 panel orientation, grow the width.
    int landscapeW = static_cast<int>((800.0 * w / h) + 0.5);
    landscapeW = (landscapeW + 4) / 8 * 8;
    if (landscapeW < 800) landscapeW = 800;
    if (landscapeW > 2000) landscapeW = 2000;
    display.configure(static_cast<uint16_t>(landscapeW), 480);
  }
  __android_log_print(ANDROID_LOG_INFO, "CrossPoint", "panel %ux%u physical (portrait frame %ux%u) for screen %dx%d",
                      static_cast<unsigned>(display.getDisplayWidth()), static_cast<unsigned>(display.getDisplayHeight()),
                      static_cast<unsigned>(display.getDisplayHeight()), static_cast<unsigned>(display.getDisplayWidth()),
                      w, h);
}

JNIEXPORT jboolean JNICALL Java_com_crosspoint_reader_NativeBridge_nativeCopyFrame(JNIEnv* env, jclass, jobject bitmap) {
  AndroidBitmapInfo info;
  const int rc = AndroidBitmap_getInfo(env, bitmap, &info);
  if (rc != ANDROID_BITMAP_RESULT_SUCCESS) return JNI_FALSE;
  const int W = display.getDisplayWidth();   // physical landscape width
  const int H = display.getDisplayHeight();  // physical landscape height
  const int WB = display.getDisplayWidthBytes();
  const uint8_t orient = display.hostOrientation();
  const bool landscape = (orient == 1 || orient == 3);
  const int LW = landscape ? W : H;  // logical frame width  (the bitmap's width)
  const int LH = landscape ? H : W;  // logical frame height (the bitmap's height)
  if (info.format != ANDROID_BITMAP_FORMAT_RGB_565 || info.width != LW || info.height != LH) return JNI_FALSE;
  void* pixels = nullptr;
  if (AndroidBitmap_lockPixels(env, bitmap, &pixels) != ANDROID_BITMAP_RESULT_SUCCESS) return JNI_FALSE;
  const uint8_t* fb = display.getFrameBuffer();
  const bool inverted = display.isInverted();
  const bool gray = display.grayFrameActive();
  const uint8_t* base = gray ? display.grayBase() : fb;
  const uint8_t* lsb = gray ? display.grayLsb() : nullptr;
  const uint8_t* msb = gray ? display.grayMsb() : nullptr;
  const bool gray16 = display.gray16FrameActive() && display.gray16Frame() != nullptr;
  const uint8_t* g16 = gray16 ? display.gray16Frame() : nullptr;
  // GfxRenderer::tapToLogical() maps logical -> physical; this is its inverse
  // in pixels, per orientation (LW/LH are the logical frame's dimensions):
  //   0 Portrait:          px = ly,       py = H - 1 - lx
  //   2 PortraitInverted:  px = W - 1 - ly, py = lx
  //   1 LandscapeCW:       px = W - 1 - lx, py = H - 1 - ly
  //   3 LandscapeCCW:      px = lx,       py = ly
  for (int ly = 0; ly < LH; ly++) {
    auto* row = reinterpret_cast<uint16_t*>(static_cast<uint8_t*>(pixels) + ly * info.stride);
    for (int lx = 0; lx < LW; lx++) {
      int px, py;
      switch (orient) {
        case 2: px = W - 1 - ly; py = lx; break;
        case 1: px = W - 1 - lx; py = H - 1 - ly; break;
        case 3: px = lx; py = ly; break;
        default: px = ly; py = H - 1 - lx; break;  // Portrait
      }
      uint16_t shade;
      if (gray16) {
        const uint32_t p = static_cast<uint32_t>(py) * W + px;
        const uint8_t byte = g16[p >> 1];
        const int level = (p & 1) ? (byte & 0x0F) : (byte >> 4);  // 0 paper .. 15 ink (already night-mode aware)
        shade = gray565(static_cast<uint8_t>((255 * (15 - level) + 7) / 15));
      } else if (base) {
        const int idx = py * WB + (px >> 3);
        const uint8_t mask = static_cast<uint8_t>(1u << (7 - (px & 7)));
        const bool baseWhite = (base[idx] & mask) != 0;
        if (gray && lsb && msb) {
          const bool maskL = (lsb[idx] & mask) != 0;
          const bool maskM = (msb[idx] & mask) != 0;
          if (maskL && maskM)
            shade = kShadeDark;
          else if (!maskL && maskM)
            shade = kShadeLight;
          else
            shade = baseWhite ? kShadeWhite : kShadeBlack;
        } else {
          shade = baseWhite ? kShadeWhite : kShadeBlack;
        }
        if (inverted) {
          if (shade == kShadeBlack)
            shade = kShadeWhite;
          else if (shade == kShadeWhite)
            shade = kShadeBlack;
          else if (shade == kShadeDark)
            shade = kShadeLight;
          else if (shade == kShadeLight)
            shade = kShadeDark;
        }
      } else {
        shade = kShadeWhite;
      }
      row[lx] = shade;
    }
  }
  AndroidBitmap_unlockPixels(env, bitmap);
  return JNI_TRUE;
}

}  // extern "C"
