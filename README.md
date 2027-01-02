# CrossPoint Reader for Android

CrossPoint Reader (https://github.com/crosspoint-reader/crosspoint-reader) built for Android and
used as a HOME launcher, targeting the Samsung Galaxy A7 2018 (SM-A750FN, LineageOS 20 / Android 13,
arm64-v8a).

## What this is

The upstream firmware is ESP32 C++ (Arduino + FreeRTOS + PlatformIO). This project compiles **the
firmware itself** — its `ActivityManager`, `HomeActivity`, `LibraryListActivity`,
`FileBrowserActivity`, `EpubReaderActivity` (+ reader toolbar/menus), `SettingsListActivity`, the
`components/` themes (Lyra, RoundedRaff, Base), `FreeInkUI` widgets, `GfxRenderer`, `EpdFont`, the
`Epub`/`Section` layout engine and the firmware's own HTTP server (`CrossPointWebServer` + WebDAV) —
with the NDK and supplies Android implementations of the hardware layer plus Arduino/FreeRTOS shims.

| Upstream piece | Android side |
| --- | --- |
| `src/activities/**`, `src/components/**`, `src/*.cpp` (except `main.cpp` and ESP-only `platform/`) | Compiled unchanged. `native/src/app.cpp` replaces `main.cpp`: defines the firmware globals, runs setup/loop on a thread, bridges JNI. |
| `lib/GfxRenderer`, `lib/EpdFont`, `lib/Epub` (+ PNGdec, JPEGDEC, AnimatedGIF, CoverToBmpConverter, miniz, expat, ArduinoJson, QRCode) | Compiled unchanged; see "Local changes to upstream" for the few portability edits. |
| `lib/hal/HalDisplay` | `native/hal/HalDisplay.*`: 800x480 1-bit framebuffer + overlay grayscale planes (LSB/MSB masks as written by `GfxRenderer::grayPlanePixel`). The host composites 4-level gray and rotates to 480x800 for the phone screen. |
| `lib/hal/HalStorage` | `native/hal/HalStorage.*`: POSIX files; firmware paths (`/books`, `/.crosspoint`, `/fonts`, `/plugins`, `/dictionaries`, `/screenshots`) map onto the storage root (`/sdcard/CrossPoint` with All-files access, else the app's external files dir). SdFat open-flag semantics preserved (update streams readable while written), `rmdir` is empty-dir only while `removeDir` is recursive (as `SDCardManager::removeDir`), and `HalFile::modificationTime()` returns the real mtime. |
| `lib/hal/HalGPIO` | `native/hal/HalGPIO.*`: firmware built with `FREEINK_CAP_TOUCH=1`; Android MotionEvents become the firmware's touch events (tap / swipe / long press / two-finger pinch, native frame) and keys become the X4's physical buttons. |
| `HalClock`, `HalPowerManager`, `HalSystem`, `HalFrontlight`, `HalMemory` | `native/hal/*`: phone clock, real battery percentage (Java `BatteryManager` → JNI), real frontlight = window brightness + amber warmth (`BrightnessBridge`), real memory from `/proc/meminfo`; deep sleep is a no-op (the host owns the screen and suspends the loop). |
| `HalTiltSensor` (tilt page turn) | `native/hal/HalTiltSensor.cpp` is the upstream tilt state machine, fed by the phone gyroscope: `app/.../ImuBridge.java` registers `SensorManager` `TYPE_GYROSCOPE` while a reader is open with tilt enabled (and unregisters on leaving the reader, so the launcher idles without the gyro), converts rad/s to deg/s, and the firmware polls it at 20 Hz. Same 270°/s flick threshold, cooldown and orientation mapping as upstream. |
| Arduino `WiFi` / `Network` | `native/shim/WiFi.h` + `native/src/wifi_bridge.cpp` → `app/.../WifiBridge.java`: real phone Wi-Fi state (system default network callback), network scan, join via the system `WifiNetworkSpecifier` prompt, DNS via `getaddrinfo`. `softAP()` starts Android's **local-only hotspot** (`WifiManager.startLocalOnlyHotspot`); the system picks the SSID/passphrase, which `softAPSSID()/softAPPassword()` report back to the firmware UI. |
| `ESPmDNS.h` (Arduino mDNS responder) | `native/src/mdns_responder.cpp`: a small RFC 6762 responder on 224.0.0.251:5353 (with `WifiManager.MulticastLock`) answering A / PTR / SRV / TXT for `<host>.local`, `_http._tcp` (port = the bound HTTP port) and `_services._dns-sd`. |
| `DNSServer.h` (captive portal DNS) | `native/src/dns_server.cpp`: UDP responder for the AP mode. Android apps cannot bind port 53, so it reports failure and the captive portal does not run; the hotspot IP/URL on screen still works. |
| Arduino `WebServer` (3.x API) / `NetworkClient` | `native/src/webserver_impl.cpp` + `wifi_client.cpp`: a real HTTP/1.1 server on POSIX sockets (GET/POST/PUT/DELETE/WebDAV methods, multipart upload, raw bodies, chunked replies, middlewares, `RequestHandler`s). Port 80 is not bindable by Android apps, so the server falls back to 8080 and the File Transfer screen shows `http://<ip>:8080/`. |
| `WebSocketsServer` (links2004 API) | `native/src/websocket_server.cpp`: RFC 6455 server on POSIX sockets (handshake, masked frames, fragmentation, ping/pong, close, TEXT/BIN/CONNECTED/DISCONNECTED events) for the firmware's fast binary upload path (`START:` → `READY` → BIN frames → `PROGRESS:`/`DONE`). Port 81 falls back to 8081, matching the web UI's `HTTP_PORT + 1`. |
| `freeink::SecureClient` (SecureNet, upstream) | `native/src/secure_client_android.cpp` + `app/.../TlsBridge.java`: TLS via Android's `javax.net.ssl` `SSLSocket` (TLS 1.3/1.2, `setInsecure()` or a PEM root via `setCACert()`, short poll reads for the firmware's non-blocking loops). `SecureHttpClient`, `HttpDownloader`, `OtaUpdater`, the OPDS browser and KOReader sync run unchanged on top of it. |
| Upstream `OtaUpdater.cpp` | Compiled as-is: the GitHub release check works over TLS; `installUpdate()` finds no ESP OTA partition and reports the firmware's normal error. |
| `Print`/`Stream`/`String`/`Preferences`, `MDNS`, `DNSServer`, `Client`, `esp_*` headers, FreeRTOS tasks/queues/semaphores/notifications | `native/shim/`, `native/src/freertos_shim.cpp`, `android_runtime.cpp`, `serial_shim.cpp` |
| ESP OTA partition flashing, LCP device crypto | `native/src/ota_stub.cpp`: compile and report unsupported (no ESP partitions; LCP device enrollment needs upstream's CI release key). Book keys, content protection and crypto are the real implementations (`content_crypto_android.cpp` + `CryptoBridge.java`). |

### Firmware defaults on this build

* Device profile: **Xteink X4 Pro** (`FREEINK_DEVICE_X4PRO=1 BOARD_HAS_PSRAM=1`), the firmware's own
  upstream `env:x4pro` profile: 800x480 SSD1677 panel, GT911-class touch (`FREEINK_CAP_TOUCH`
  follows from the profile), PSRAM. It is the only profile that matches what the Android host
  really provides (touch + lots of heap) and it turns on the firmware's 800x480-tuned extras that
  the C3 X4/X3 profile lacks:
  * **Vector fonts** (`CROSSPOINT_VECTOR_FONTS`): the SDK's FreeInkFont engine (FreeType +
    stb_truetype) is compiled in; `.ttf`/`.otf` files in `/fonts` are listed under Text settings →
    Reader Font Family and rendered at any point size (built-in Noto Sans / Ubuntu fonts remain).
  * **Page prerendering** (`PRERENDER_BUILT`): the strip grayscale upload path is implemented
    (`writeGrayscalePlaneStrip` fills the LSB/MSB planes; `displayGrayBuffer` presents first, then
    runs the prerender hook), so logcat shows `Prerendered page N` and
    `Page render (tiled async, prerendered)`; a page turn is a copy, no layout.
  * Full-height grayscale planes via `BOARD_HAS_PSRAM` instead of 80-row strips.
  * **16-level gray UI** (`CROSSPOINT_GRAY_UI=1`, the Metalio E-Ink4-Plus feature): every
    non-reader screen is composed by the firmware as an anti-aliased packed 4-bit frame
    (`HalDisplay::displayGray16Image`); `nativeCopyFrame` expands it to 16 true shades in the
    RGB565 frame. Text edges, icons and corners are smooth instead of 4-level.
  * **Scaled touch UI** (`CROSSPOINT_UI_SCALE=1`, `CROSSPOINT_HIRES_UI_ICONS=1`): the profile's
    `uiScale` 1.2 enlarges every layout/text/icon by 20 % and uses the hi-res icon artwork.
  * **Frontlight = phone display** (`HalFrontlight` is real: `present()` and
    `hasColorTemperature()` are true): the firmware's Brightness slider drives the window's screen
    brightness override (1-100 % -> 0.02-1.0; light off = system brightness), and the Warmth slider
    drives an amber colour-matrix filter applied over the rendered page (0 = neutral, 100 = strong).
    Control-centre panel (tap the status-band / swipe down from the top), reader menu, Settings,
    Edge Swipes for Light, About and the plugin light service all work.
  * **Panel sized to the device**: at startup `MainActivity` passes the screen size; portrait
    logical width stays 480 and the height follows the screen aspect (Galaxy A7 1080x2220 ->
    480x984, physical 984x480), so the frame fills the panel with no letterbox bars and the
    Reader shows more lines per page. `nativeFrameWidth/Height` and the tap mapping use the same
    geometry.
  * The profile's own I2C/GPIO frontlight/RTC/IMU drivers never run on Android; `native/hal/`
    provides the clock (`HalClock`), battery (`HalPowerManager`), gyroscope tilt (`HalTiltSensor`)
    and vibrator haptics (`HalHaptics` -> `HapticBridge.java`).
  * **Sleep / wake**: the host loop runs upstream's `getSleepTimeoutMs()`; on timeout it calls
    `activityManager.goToSleep(true)` (firmware sleep screen) and releases the screen wake flag so
    Android's display timeout turns the panel off. `ACTION_SCREEN_OFF/ON` pause and resume the
    firmware loop; waking returns to Home and re-arms keep-awake. Any touch resets the timer.
  * `GET /api/status` reports `"device":"xteink_x4_pro"`, `"embeddedFonts":true`.
* **LCP DRM** (`CryptoBridge.java` + `native/src/content_crypto_android.cpp`): upstream
  `ContentProtection.cpp`, `BookKey.cpp`, the SDK's `ProtectedBook`/`Zip`/`LcpLicense` are compiled;
  `freeink::content::Crypto` runs on Android JCA/Conscrypt (AES-CBC/GCM, SHA-1/256, HKDF, raw RSA,
  X25519) instead of wolfSSL. The web plugin crypto API was exercised against it on device
  (`sha256("abc")`, AES-CBC encrypt/decrypt round-trip). Device-key enrollment (`lcpdevice`) still
  needs upstream's CI-injected release key, so only passphrase/LCPL unlocks can work there.
* Version string `2.2.2-android` (single source: `cpVersion` in `app/build.gradle.kts`,
  overridable with `-PcrosspointVersion=<tag>`; the release workflow passes the tag so
  `CROSSPOINT_VERSION` always equals the GitHub release tag and "Check for Updates" says the
  installed build is current after updating).
* SD fonts from `/fonts` (`.ttf`, `.otf`, `.cpfont`) are discovered by the firmware's font registry;
  `/fonts` and `/dictionaries` are created at boot so files can be pushed with `adb push`.
* Input: volume keys = Up/Down (list navigation and previous/next page in the reader), Enter/DPAD
  centre = Confirm, Back = Back, touch = tap/swipe/long-press. HOME always returns to Home.
* Reader tap zones default to the firmware default (centre = reader menu; pages turn by swipe);
  the grid is configurable in Settings → Controls.
* Bluetooth page turner: BLE HID-over-GATT central on Android (`BleBridge.java`) — see "Known gaps".

## Local changes to upstream

`patches/upstream-android.patch` touches only the following upstream files (everything else is
untouched `a61c79d`). Every change except the CSS fallback is behind `#if CROSSPOINT_ANDROID`, so
a non-Android build compiles the file exactly as upstream: this is checked by the simulator parity
run below.

* `lib/Epub/Epub/css/CssParser.cpp` — Android `std::from_chars` floating-point fallback
  (`#if defined(__ANDROID__)`; upstream's own full `from_chars` is used on other hosts).
* `lib/I18n/translations/english.yaml` — 4 Android-only strings (APK install row, storage folder
  row, USB Drive MTP hint).
* `src/activities/browser/OpdsBookBrowserActivity.cpp` — local LCP fulfillment (`<name>.lcpl` +
  `<name>.epub` sibling) and on-device basic-profile passphrase unlock; the upstream LCP service
  path is the `#else` branch.
* `src/activities/network/CrossPointWebServerActivity.h/.cpp` — show the bound port in the File
  Transfer URL/QR when it is not 80, the hotspot SSID/passphrase the host actually created, and
  clear the stale Wi-Fi mode before USB Drive.
* `src/activities/network/UsbDriveActivity.h/.cpp` — Android MTP hint screen instead of the raw
  USB-MSC handover (non-exclusive loop, no host timeout, no `beginUsbDrive()`).
* `src/activities/network/WifiSelectionActivity.cpp` — the phone's current network is treated as
  saved and connects without a password prompt (the host attaches to the existing connection).
* `src/activities/reader/EpubReaderActivity.h/.cpp` — two-finger pinch font-size step enabled
  (upstream's Metalio-only gate) via the SDK `classifyPinch`/`wasPinch` path.
* `src/activities/settings/AboutActivity.cpp` — Android device rows (phone model, Android version,
  `/data` and `/sdcard` sizes, `480x984` resolution, Multi-touch, Android View).
* `src/activities/settings/OtaUpdateActivity.cpp` — APK update flow (skip Wi-Fi picker, return to
  settings after the installer opens, repaint on NO_UPDATE/FAILED).
* `src/activities/settings/SettingsActivity.h/.cpp` — Android rows (`Check for Updates` → APK,
  `Install APK from Storage`, `Storage Folder (USB/MTP)`).
* `src/network/CrossPointWebServer.h/.cpp` — `getPort()`, recording the bound HTTP/WS ports
  (8080/8081 fallback), `screenWidth/Height` from `HalDisplay`, repaint after `POST /api/settings`.
* `src/network/OtaUpdater.cpp` — GitHub release APK check/download for the launcher repo, exact
  tag match = up to date.
* Generated at build time, not committed: `lib/I18n/I18n*.h|cpp` (`scripts/gen_i18n.py`) and
  `src/network/html/**.generated.h` (`scripts/build_html.py`) — the same hooks PlatformIO runs.

## UI parity with upstream (desktop simulator)

`tools/simulator_parity.ps1` builds the firmware twice in the official
[crosspoint-simulator](https://github.com/crosspoint-reader/crosspoint-simulator) (SDL, X4 Pro
touch profile, `SIMULATOR_DEVICE_X4_PRO`):

1. a clean copy of upstream `a61c79d` (reference), and
2. this repo's `upstream/` with `patches/upstream-android.patch` applied.

Both run the same scripted tap/swipe tour on the same SD fixture and settings, and every
screenshot's pixel payload (BMP after the 54-byte header, SHA-256) and every
`CROSSPOINT_SIM_SCREEN_TEXT` frame line must be identical. Result on 2.2.3: **identical** for
Home, Library, Reader (page + toolbar + next page), File Browser, File Transfer, Settings and the
System section, in both day and night polarity (pixel hashes e.g. Home `d5331db228`, Library
`513df5de11`, Reader `513df5de11`, File Transfer `553e84e886`, Settings `0124598b68`, night Home
`482d24ed9a`; 12 screen-text frames identical). The simulator's Android-compatible host changes
(`patches/simulator-host.patch`, applied to the simulator checkout by the script) only add the
newer `HalDisplay` flags/`setGlassFrame`/`UI_SCALE` and a MinGW `localtime_r` shim so the current
upstream sources compile; they do not change rendering.

Run: `.\tools\simulator_parity.ps1` (needs PlatformIO, MSYS2 UCRT64 gcc + SDL2 + OpenSSL on
Windows; first run installs the simulator's PlatformIO libraries and builds ~8 minutes, later runs
are incremental). Simulator output screenshots are in the script's temp work dir
(`%TEMP%\crosspoint-sim-parity\artifacts`); copies of the key frames are in
`docs/screenshots/simulator-parity/`.

## Layout

```
upstream/     CrossPoint Reader (develop @ a61c79d) + freeink-sdk submodule — not committed;
              created by scripts/setup-upstream.ps1 and patched with patches/upstream-android.patch
patches/      upstream-android.patch (the only edits to upstream files)
scripts/      setup-upstream.ps1 (clone upstream at the pinned revision, submodule, patch, codegen)
native/       NDK CMake project producing libcrosspoint.so
  shim/       Arduino/ESP/FreeRTOS/firmware-3rd-party headers
  hal/        Android HalDisplay / HalStorage / HalGPIO / HalMemory / HalClock / HalPowerManager / ...
  src/        app.cpp (host + JNI), freertos_shim, webserver_impl, websocket_server, wifi_bridge,
              wifi_client, secure_client_android, ota_stub ...
  third_party PNGdec 1.1.6, JPEGDEC, AnimatedGIF, ArduinoJson 7.4.2, QRCode (platformio.ini pins;
              vendored sources only)
app/          MainActivity (HOME + LAUNCHER), NativeBridge (JNI), WifiBridge, TlsBridge, ImuBridge
books/        sample EPUBs used for testing (Project Gutenberg + upstream test EPUBs)
docs/screenshots/upstream-ui/   on-device screenshots
```

## Build and install

Requirements: Android SDK (platform 37, build-tools 36), NDK 28.2, CMake 3.22.1, JDK 17+, Python 3
with PyYAML (`pip install pyyaml`) and Git.

```
.\scripts\setup-upstream.ps1          # clone upstream a61c79d + freeink-sdk, apply patches, codegen
.\gradlew.bat :app:assembleDebug
adb install -r app\build\outputs\apk\debug\app-debug.apk
adb shell cmd role add-role-holder --user 0 android.app.role.HOME com.crosspoint.reader
```

CMake also regenerates the i18n tables (`scripts/gen_i18n.py`) and, when missing, the web UI
headers (`scripts/build_html.py`) during configure.

## Using it with books

* Books live in **`/storage/emulated/0/CrossPoint/books`** once All-files access is granted (the
  folder shows over USB/MTP "File transfer", in the Files app, and with `adb push`); until then the
  app-private `/storage/emulated/0/Android/data/com.crosspoint.reader/files/books` is used and
  copied over automatically on the first start after the grant. The firmware's own **File Transfer**
  web UI / WebDAV (browser on the same Wi-Fi), Calibre and the OPDS browser write into the same
  place. Settings and caches live in `.crosspoint/` next to it. On the host side the firmware always
  sees this folder as `/`, `/books`, `/fonts`, `/dictionaries`.
* Reading: swipe (or volume keys) to turn pages, centre tap opens the firmware reader toolbar
  (page slider, Contents, Text, More). Settings and progress persist in `.crosspoint/`.
  With **Settings → Reading → Tilt Page Turn** set to Normal (or Inverted), a quick flick of the
  phone left/right turns the page (upstream `HalTiltSensor` → `ReaderUtils::detectPageTurn`). Debug
  builds also accept an injected rotation-rate sample so the path can be tested without moving the
  phone: `adb shell am broadcast -a com.crosspoint.reader.GYRO_SAMPLE --ef gx 400 --ef gy 0 --ef gz 0`
  (deg/s; `-400` for the previous page).
* File Transfer: Home → File Transfer → Join Network → pick the network the phone is already on →
  the screen shows `http://<phone-ip>:8080/` and a QR code for the firmware web UI; the firmware
  also advertises `crosspoint.local` and `_http._tcp` over mDNS. Wi-Fi scan needs the runtime
  location / nearby-devices permission (requested on first scan).
  * *Create Hotspot* starts Android's local-only hotspot: the screen shows the system-generated
    `AndroidShare_xxxx` network name, its Wi-Fi QR code (with passphrase when secured) and the URL
    (`http://<hotspot-ip>:8080/`, also `http://crosspoint.local:8080/`). Android only allows a
    local-only hotspot while the phone is **not** connected to Wi-Fi, so turn Wi-Fi off first (the
    launcher's status bar/Wi-Fi screen is not needed for this — use the system quick setting, then
    return to CrossPoint).
  * The firmware's hot-spot file transfers, WebDAV, settings API and the WebSocket fast upload work
    in both modes.
  * **Web font manager**: the File Transfer web UI (`Fonts` tab, or the JSON API) uploads a TTF/OTF
    for a family with `POST /api/fonts/upload` (multipart `family` + `file`) and deletes it with
    `POST /api/fonts/delete {"family":"…"}`; both are listed by `GET /api/fonts`. The same SDK
    fonts also appear under reader **Text Settings → Font** and load on demand. Two host shims were
    needed (in `native/`, no upstream changes): `webserver_impl.cpp` now returns the multipart
    lookahead bytes after a boundary to the stream (upstream's `readDataUntilDelim` consumed them,
    which truncated a `family`+`file` upload and broke every multipart POST with a field before the
    file), and `HalStorage::removeDir` is recursive like `SDCardManager::removeDir` (upstream's
    `FontInstaller::deleteFamily` uses `removeDir`, while `HalStorage::rmdir` maps to POSIX `rmdir`
    and failed on the non-empty family dir). Verified on the phone: `curl -F family=DemoFamily -F
    file=@DejaVuSans.ttf;filename=DemoFamily-Regular.ttf http://<phone>:8080/api/fonts/upload` →
    `{"ok":true}`, `/sdcard/CrossPoint/.fonts/DemoFamily/DemoFamily-Regular.ttf` stored, `DemoFamily`
    shown in Text Settings (`60-web-font-uploaded-text-settings.png`) and selected as the reader font
    (`SDFS/DBG: Streaming TTF /.fonts/DemoFamily/DemoFamily-Regular.ttf (739 KB)` → `Loaded TTF font:
    DemoFamily @ 18pt`, `61-reader-using-uploaded-font.png`); deleting the family returned
    `{"ok":true}` and removed the folder, and the reader fell back to `DejaVuSans`
    (`62-reader-font-restored-dejavusans.png`).
* Calibre Wireless: Home → File Transfer → Calibre Wireless → pick the network → the screen shows
  the setup instructions and status. Calibre on the PC (tested with Calibre 9.20 + CrossPoint Reader
  plugin v0.2.10, https://github.com/crosspoint-reader/calibre-plugins) auto-discovers the phone
  over UDP 8134 (`crosspoint (on crosspoint);8081`) and shows "Connected CrossPoint Reader".
  **One plugin patch is needed for Android**: upstream `_http_base()` assumes the firmware's HTTP API
  is on port 80 (`http://<host>/api/files`, `/mkdir`, `/delete`, `/download`, `/api/status`); on
  Android it runs on 8080. `tools/patch_calibre_plugin.py <plugin.zip>` rewrites it to use
  `ws_port - 1` (the firmware's HTTP+1 rule) and teaches the optimizer the `xteink_x4_pro` board
  name. Verified through the real Calibre GUI: "Send to device" on *Alice's Adventures in Wonderland*
  created `/Carroll, Lewis/` over HTTP (`mkdir`) and uploaded the 189,305-byte EPUB over WebSocket
  (`WS/DBG: Upload complete: … (189305 bytes in 107 ms, 1727.7 KB/s)`), the phone's Calibre screen
  showed `Receiving: Alice's Adventures in Wonderland…`, Calibre's Device view listed all 8 books on
  the phone ("Connected CrossPoint Reader [8 books]") with the sent book green-checked "In Library".
  Screenshots 52–55.

## Diagnostics

Creating `/.crosspoint/trace_locks` (in the files dir) enables FreeRTOS lock tracing to logcat tag
`CrossPointLock` on next launch.

## Known gaps

* AP mode uses Android's local-only hotspot (system-chosen SSID/passphrase, shown on the firmware
  screen) and requires Wi-Fi to be off. The captive-portal DNS responder cannot bind port 53 on
  Android, so connecting clients do not get an automatic "sign in" prompt — open the shown URL.
* mDNS advertises `<hostname>.local` and `_http._tcp`; the `.local` name is only recognised by
  devices that resolve mDNS (most desktops/phones do; some Windows setups need Bonjour/mDNS enabled
  on the active adapter). Outbound TLS is the phone's own (system trust store, or `setInsecure()`
  as the firmware does for these fetches).
* OTA on Android is an **APK self-update** (an ESP firmware image can never be installed: no OTA
  partition / bootloader). Settings -> System -> Check for Updates reads the latest GitHub Release
  of `volkanturkut/crosspoint-reader-launcher` over the firmware's TLS client (`tag_name` = version,
  asset `crosspoint-reader-android.apk`), downloads it into the app cache, validates the package and
  opens Android's installer via a `content://` provider; "Install APK from Storage" opens the system
  document picker and installs the chosen `.apk` the same way. Both were verified end-to-end on the
  phone (2.1.0-android-0.4 installed over 0.3 from the release asset and again from
  `/sdcard/Download`). `.github/workflows/release.yml` builds and attaches the APK on a version tag.
  Requires the stable update key `app/crosspoint-release.jks` (default password `crosspoint`, used
  for debug and release builds); "Install unknown apps" must be allowed for CrossPoint (done on the
  test phone with `appops set com.crosspoint.reader REQUEST_INSTALL_PACKAGES allow`).
* LCP DRM: **verified end to end** on the phone with a passphrase-protected (basic profile) LCP
  EPUB built by `tools/make_lcp_epub.py` and served by a local OPDS + LCP test server
  (`serve.py` from the same test folder): the OPDS feed's LCP license was fetched, the encrypted
  EPUB fulfilled from the license's sibling URL (`OPDS/DBG: LCP local fulfill`), the passphrase
  typed on the firmware keyboard was checked on the device (`OPDS/INF: LCP unlocked on device ...
  expires=4070908800`), the content key was stored device-wrapped (`<book>.epub.key`, 74 bytes),
  and opening the book logged `EBP/DBG: protected content; on-read access path open` and rendered
  the decrypted text pages (`42-lcp-decrypted-text-page.png`). Local fulfillment patches
  (CROSSPOINT_ANDROID only) live in `OpdsBookBrowserActivity.cpp`: if `<license-url>.epub` exists
  next to the `.lcpl` it is fetched instead of posting the license to `lcp.freeink.org`.
  Not available: production-profile licenses (confidential user-key transform) and device-key
  enrollment (`lcpdevice` needs upstream's CI-injected release key) - those still require the LCP
  service; the app reports `STR_LCP_OFFICIAL_BUILD`/`STR_LCP_UNSUPPORTED` for them.
  The OPDS catalog must serve the license as `<name>.lcpl` and the encrypted EPUB as
  `<name>.epub` next to it.
* USB Mass Storage ("USB Drive" on the X4 Pro) is not available to Android apps; instead the
  firmware runs on the public folder **`/sdcard/CrossPoint`** (books, fonts, dictionaries,
  `.crosspoint`), which Android's MTP "File transfer" shows to a PC and the Files app shows on the
  phone. Writing there needs Android's "All files access" (`MANAGE_EXTERNAL_STORAGE`): grant it via
  the firmware's **Settings -> System -> Storage Folder (USB/MTP)** row (`appops set
  com.crosspoint.reader MANAGE_EXTERNAL_STORAGE allow` from adb). On the first start after the
  grant the old `/Android/data/com.crosspoint.reader/files` content is copied over once
  (`CrossPointStorage: migration done: 46 files, 3301497 bytes`) and the root becomes
  `/storage/emulated/0/CrossPoint`; while the grant is missing the firmware keeps using the
  app-private dir as before. File Transfer (web UI/WebDAV), Calibre and adb keep working on the
  new path. File Transfer → **USB Drive** is kept in the menu (same `env:x4pro` capability as
  upstream) and opens a screen explaining that storage is already shared over MTP at
  `/sdcard/CrossPoint` (`USB/INF: Android: storage is shared via MTP...`) instead of failing with
  "Unable to start USB Drive"; Back returns to Home.
* Web font upload/delete (`/api/fonts/upload`, `/api/fonts/delete`) works on the phone via the File
  Transfer web UI/API, including the multipart lookahead and recursive-`removeDir` host fixes.
* **Structure audit (2.1.0-android, this build)** — issues found by exercising every File Transfer
  API route, the file types and the info screens on the phone, and fixed:
  * `HalStorage::removeDir` is recursive and refuses `/`, `.`, `..` and the storage root itself
    (the earlier alias to POSIX `rmdir` broke `FontInstaller::deleteFamily`, plugin uninstall and
    cache clearing; a stray `removeDir("/")` could have erased the whole card).
  * Boot creates every root the firmware scans as directories: `/plugins`, `/.plugins`,
    `/.crosspoint/plugins`, `/.dictionaries`. Older builds left zero-byte **files** named
    `plugins`, `.plugins`, `.dictionaries` (from `ensureDirectoryExists` on a file name) which the
    web UI listed as 0-byte files and which broke plugin/dictionary discovery; `mkdirs()` now heals
    them into directories (`ls /sdcard/CrossPoint` shows `drwxrwx---` for all of them).
  * HTTP `Expect: 100-continue` is answered immediately (`HTTP/1.1 100 Continue`): curl on uploads
    >1 KB stalled for a second per request before; an `Expect: 100-continue` 200 KB upload now
    completes in 0.26 s.
  * File API regression pass on the phone: `/mkdir`, `/rename`, `/move`, `/delete` (JSON/query/form),
    `/upload` (multipart), `/download` (200 KB SHA-256 match), `/api/fonts` upload/delete,
    `/api/settings`, `/api/opds` add/delete, `/api/wifi` add/delete, WebDAV `PROPFIND`/`MKCOL`/
    `PUT`/`GET`/`COPY`/`MOVE`/`DELETE` (file + collection), `GET /api/status` — all 2xx.
  * **About** showed placeholder data on Android (fake chip `Android rev 1`, `0 MB` flash, profile
    `800x480` resolution, fake MAC and no device identity). It now reads the phone: Device
    `SM-A750FN / Xteink X4 Pro`, Chip `Android 13`, Flash = real `/data` size from `statvfs`,
    SD Size/Used/Free = `/sdcard` `statvfs`, Display `Android View`, Resolution `480x984` (the
    configured panel, not UI-scaled `400x820`), Touch `Multi-touch`, and the real derived MAC.
  * **Wi-Fi MAC** was `02:00:00:00:00:00` everywhere (Android 10+ blocks `wlan0`'s hardware address
    and `WifiInfo.getMacAddress()` is a placeholder). `WifiBridge.getMac()` now derives a stable,
    unique, locally-administered MAC from `ANDROID_ID` (`02-38-a0-5e-cd-38`, shown on the Wi-Fi
    screen; `esp_read_mac()`/`WiFi.macAddress()` return it, so the DHCP hostname
    `CrossPoint-Reader-0238A05ECD38` and credential obfuscation are stable). Note: credentials saved
    by builds that used the old constant seed are rejected by the CRC check and dropped (the
    phone's own Wi-Fi connection never needs them).
  * `WifiSelectionActivity`: the network the phone is already connected to is marked `+` (saved) and
    connects without asking for a password (the phone already holds it; a specifier join would
    otherwise prompt). The network list now shows 7 real networks with `+` on the connected one.
  * `WifiSelectionActivity` connects to the phone's current network through the saved-credential
    path (`WIFI/DBG: Connected with saved/open credentials, completing immediately`) and does not
    try to auto-pick a different row at entry: the row the user taps is always the one that
    connects (`WiFi/DBG: Android: phone is connected to AtlantisNet_5G 117970`).
  * **`GET /api/status`** reported the profile's `800x480` instead of the phone panel; it now reports
    `screenWidth:480, screenHeight:984` from `HalDisplay`.
  * `UsbDriveActivity` is no longer an exclusive-storage loop on Android, so Back is processed (the
    previous build could only leave that screen via HOME) and the stale Wi-Fi mode from the File
    Transfer screen is cleared before it opens (otherwise `onExit`'s `silentRestart()` overrode the
    screen with Home).
  * `MainActivity` unregisters the debug pinch receiver on destroy (no more
    `IntentReceiverLeaked` warnings when the activity is recreated).
  * Removed three uncompiled dead stub files (`book_key_stub.cpp`, `content_protection_stub.cpp`,
    `crypto_stub.cpp`) whose comments claimed DRM was unsupported; LCP/book keys are real.
  * **Book formats verified on the phone**: EPUB (incl. LCP-protected, images, tables), TXT
    (`TXT/DBG: Converting TXT/MD to HTML`, rendered), XTC (`tools/make_xtc.py` → 3 pages, 480x800
    XTG, `XTC/DBG: Loaded XTC ... (3 pages)`, page rendered — screenshots 67), PNG and BMP through
    `BmpViewer` (`PNG 800x480 -> 480x288`, `Decoding PNG`, BMP 800x480 shown). Screenshots 63–68.
  * **In-app screenshot** (reader menu → Screenshot) saves a real 480x984 1-bpp BMP under
    `/screenshots/<title>/…_ch1_p1_0pct_<ms>.bmp` (59,102 bytes, header verified).
* **Night mode is global again** (2.2.1): the 16-level gray UI bypassed `nativeCopyFrame`'s
  polarity flip, so `screenInverted` only affected the reader. On a real panel the driver
  complements every 16-level frame under `setInverted(true)` (`freeink-sdk` `FreeInkDisplay.h`,
  `EpdiyDriver.cpp` `levels[i] ^ (inverted ? 0xFF : 0)`); `HalDisplay::displayGray16Image` now
  applies the same complement, matching `GfxRenderer::composeGrayImageRows`'s own inverted edge
  levels. Verified on the phone with `screenInverted=1` on Home, Settings, Library, File Transfer
  and the reader (screenshots 69–71), toggled both on-device (Display → Night Mode flips the
  screen immediately, persisted to `settings.json`) and through the web API.
* **Full-bleed panel in both polarities** (2.2.2): the native frame height is rounded to a
  multiple of 8 (480x984 for the 1080x2220 panel), so `updateGeometry()` left a 3 px bar at top
  and bottom that stayed white (`View` background) — visible as white lines on Home/Settings in
  night mode. `ReaderView.updateGeometry` now stretches the frame into an aspect gap of ≤ 8 px
  (no bars), and the view background follows the firmware polarity
  (`NativeBridge.isInverted()` → black in night mode) for devices where letterboxing remains.
  Verified on the phone: rows 0–2 and 2217–2219 are `rgb=0,0,0` with `screenInverted=1` and
  `rgb=255,255,255` with `screenInverted=0` on Home and File Transfer (screenshot 77).
* **Web settings repaint at once**: `POST /api/settings` now calls
  `activityManager.requestUpdate()` after applying settings, so night mode/theme changes from the
  browser show on the phone without touching it (`Applied 1 setting(s)` → screen flips within
  ~1 s).
* **Clock follows the phone's timezone**: the firmware's timezone setting defaults to UTC (255);
  on first Android start `NativeBridge` pushes the phone's standard UTC offset and `app.cpp`
  picks the matching entry from the firmware's timezone table (`CLK/INF: Android timezone default
  -> Moscow / Istanbul / Riyadh (180 min)`, `clockTimezone` persisted). The Clock screen then
  shows local time (16:09) instead of 13:02 UTC (screenshot 73).
* **Updates actually converge**: `CROSSPOINT_VERSION` was hard-coded `2.1.0-android` while releases
  are tagged `2.2.0-android`, so the OTA check (`isUpdateNewer`) always offered the same release.
  Now the APK version (`versionName`/`versionCode`, native `CROSSPOINT_VERSION`) comes from
  `cpVersion` in `build.gradle.kts` and the release workflow passes the pushed tag; the Android
  update check also treats the exact tag as up to date. Verified end to end on the phone: installed
  the old `2.2.0-android` release APK (built-in version `2.1.0-android`, `versionCode 4`) → Check
  for Updates offers `2.2.1-android` (screenshot 74) → downloads the release APK over TLS →
  Android's "Do you want to update this app?" dialog (screenshot 76) → updated in place to
  `versionCode 6`, `versionName 2.2.1-android` → re-check logs
  `Checking for update (current: 2.2.1-android)` … `No new update available` (screenshot 75;
  screenshot 72 on the debug build). A build already on 2.2.1 also reports no update.
  `OtaUpdateActivity` now requests a repaint in the NO_UPDATE / FAILED branches too (those
  branches returned without `requestUpdate()`, leaving the previous "checking…" frame).
* Calibre Wireless: works end to end through the Calibre GUI (Calibre 9.20, CrossPoint Reader
  plugin v0.2.10, "Send to device" verified; see "Using it with books"). The upstream plugin assumes
  HTTP port 80; `tools/patch_calibre_plugin.py` adapts it to the 8080/8081 Android ports (the
  upstream repo should get the same HTTP+1 fix).
* BLE page turner: implemented for Android as a BLE HID-over-GATT central (`BleBridge.java`:
  `BluetoothLeScanner` scan, `BluetoothGatt` connect, HID service 0x1812 discovery, Report/Report
  Map/Protocol Mode, CCCD notifications, report-map usage-page parsing; `native/src/ble_radio_android.cpp`
  implements `bleturner::port` and decodes keyboard-page 0x07 and consumer-page 0x0C reports into key
  presses / raw edges for upstream's `Runtime.cpp`). Settings -> Connectivity -> Bluetooth Page
  Turner shows the toggle, Scan for Remotes and Paired Remotes; the reader starts the radio on page
  show. Verified on the phone: the settings screen lists "Scan for Remotes" (`CrossPointBle: LE scan
  started`), the toggle went On (`begin -> ok`), and in a book a simulated link + injected HID reports
  turned pages (`key usage 0x4F ... -> next`, consumer `0xE9 ... -> next`, `key usage 0x50 ... ->
  previous`). Real-link check: with a Windows BLE peripheral (`tools/ble_hid_peripheral.py`,
  WinRT `GattServiceProvider` advertising the HID service) the phone's LE scan found it
  (`VOLKANPC`), the direct `BluetoothGatt` connect succeeded (`GATT connection state 2 (status 0)`,
  `discoverServices -> true`, `onServicesDiscovered status=0 services=7`), and then the OS refused
  the HID notification registration for a third-party app: `SecurityException: Need BLUETOOTH
  PRIVILEGED permission` (an Android 13+ platform restriction against HID sniffing, unchanged in
  Android 14; fixed only in Android 15). The bridge therefore falls back to Android's own HID host:
  it bonds the remote (`createBond()`, system pairing dialog) and treats the target as linked when
  `BluetoothManager.getConnectedDevices(HID_HOST)` reports it (`hidHostLinked()`), after which
  the system delivers the remote's keys as ordinary key events. With the Windows soft peripheral the
  bond was rejected by the PC (the PC answered SMP with a passkey request and never completed the
  pairing: `smp_proc_pairing_cmpl: Pairing process has failed ... SMP_RSP_TIMEOUT`), so the bond
  step and a real physical BLE HID remote remain untested; on a real remote the system pairing
  dialog is the remaining manual step. Direct `GATT 133` connects are retried in autoConnect mode.
  * HID-host key path verified on the device without hardware: a debug-only broadcast
    (`am broadcast -a com.crosspoint.reader.BLE_HID_HOST --ez linked true --es addr AA:BB:CC:DD:EE:FF`)
    makes `hidHostLinked()` report the bonded remote as linked. The reader then shows the book in
    the status bar (no "Bluetooth Failed") and Android key events delivered the way the HID host
    delivers a remote's keys turn the pages: `KEYCODE_DPAD_RIGHT` -> page 1/9 -> 2/9, and the
    consumer-page media keys now mapped in `NativeBridge.onKeyEvent` (`KEYCODE_MEDIA_NEXT`/`_PREVIOUS`
    -> Down/Up) and `KEYCODE_PAGE_DOWN`/`PAGE_UP` each turned the page
    (`Progress saved: ... offset=553 page=2` / `offset=248 page=1`; screenshots 50 (before the link: "Bluetooth Failed"), 51 (linked: book title, page 2/9)).
* **Two-finger pinch in the reader steps the font size** (spread = larger, pinch in = smaller).
  Upstream gates this to the Metalio E-Ink4-Plus board ("until the other multi-touch boards are
  tested"); on Android the host supplies real multi-touch, so the gate is opened under
  `CROSSPOINT_ANDROID` (`EpubReaderActivity.cpp`). `ReaderView` cancels the single-contact stream
  when a second finger lands, tracks both contacts and passes their start/end points to
  `NativeBridge.nativePinch`, which classifies the gesture with the SDK's own
  `classifyPinch()` (`MultiTouchGestureMath.h`) and posts the scale to `HalGPIO::postPinch` →
  `wasPinch()`. Verified on the device (debug broadcast exercising the same native call as real
  touch): spread `PINCH scale=2.667` enlarged the text (page 3/10 → 3/11, `58-…after-pinch-out.png`),
  pinch-in `PINCH scale=0.333` shrank it again (`59-…after-pinch-in.png`), and a rotation gesture is
  rejected (`two-finger gesture not a pinch`). Debug broadcasts: `com.crosspoint.reader.PINCH --ef
  scale 1.3` (direct scale) and `com.crosspoint.reader.PINCH_POINTS` (s1x,s1y,s2x,s2y,e1x,e1y,e2x,e2y).
  A real two-finger MotionEvent was not driven from adb (no multi-touch injection without root).
* **Power key**: Android's window manager normally intercepts `KEYCODE_POWER` before apps see it;
  if a ROM/build does deliver it, `NativeBridge.onKeyEvent` now forwards it as the firmware's
  `BTN_POWER`, so the firmware's power-button settings (sleep, double-press frontlight, page turn)
  would apply unchanged.
* Tilt page-turn uses the phone's gyroscope (Settings -> Reading -> Tilt
  Page Turn: Normal / Inverted; the firmware's upstream `HalTiltSensor` state machine and
  `ReaderUtils::detectPageTurn` do the rest).
* AnimatedGIF's `MAX_WIDTH` limit matches upstream (3072).
* **Orientation** (Reader menu -> More -> Reading Orientation: Portrait, Landscape CW, Portrait
  180°, Landscape CCW) is handled by the host: `nativeCopyFrame` maps the physical panel into the
  logical frame for each orientation (`renderer.getOrientation()` is passed to `HalDisplay` every
  loop), `nativeTouch` applies the inverse map, and `ReaderView` rotates landscape frames by ±90°
  (turn the phone sideways to read) while the frame geometry swaps to 984×480. Verified on the
  phone: switching to Landscape CW rotated the page, and a tap on the "Toggle Bookmark" row hit the
  right entry (`Toggle bookmark at spine 1, page 2`).
* Memory stats are real: `HalMemory` and `ESP.getFreeHeap()` read `MemAvailable`/`MemTotal` from
  `/proc/meminfo` (cached 1 s / 500 ms), so `GET /api/status` shows e.g. `freeHeap=2453155840` on a
  4 GB phone instead of a constant.
* A `WifiManager.WifiLock` (`WIFI_MODE_FULL_HIGH_PERF`) is held while the firmware has Wi-Fi on
  (`CrossPointWifi: WifiLock held` on begin/join, `WifiLock released` on disconnect), so uploads
  and downloads do not stall when the screen dims.

### Phone settings that matter

* **Restricted networking mode** (Settings → Network & internet → Restricted networking mode) must be
  OFF, otherwise Android blocks all network traffic for apps not on the system allowlist — CrossPoint
  included (symptom: `CrossPointTls: TLS connect ... SocketTimeoutException`).
* Wi-Fi scanning needs the runtime *Location* / *Nearby devices* permissions (requested on first scan).
