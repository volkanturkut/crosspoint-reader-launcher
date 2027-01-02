cmake_minimum_required(VERSION 3.22)
project(crosspoint_native C CXX)

get_filename_component(UPSTREAM "${CMAKE_CURRENT_SOURCE_DIR}/../upstream" ABSOLUTE)
get_filename_component(SDK "${UPSTREAM}/freeink-sdk" ABSOLUTE)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS ON)
set(CMAKE_C_STANDARD 11)

set(CP_INCLUDES
  "${CMAKE_CURRENT_SOURCE_DIR}/shim"
  "${CMAKE_CURRENT_SOURCE_DIR}/hal"
  "${CMAKE_CURRENT_SOURCE_DIR}/src"
  "${UPSTREAM}/src"
  "${UPSTREAM}/src/network"
  "${UPSTREAM}/src/activities"
  "${UPSTREAM}/src/components"
  "${UPSTREAM}/lib"
  "${UPSTREAM}/lib/hal"
  "${SDK}/libs/hardware/BoardConfig/include"
  "${SDK}/libs/font/FreeInkFont/include"
  "${SDK}/libs/font/FreeInkFont/third_party/freetype/include"
  "${SDK}/libs/font/FreeInkFont/third_party/stb"
  "${SDK}/libs/book/ContentProtection/include"
  "${SDK}/libs/ui/FreeInkUI/include"
  "${SDK}/libs/assets/Icons/include"
  "${SDK}/libs/network/BleKeyboardHost/include"
  "${SDK}/libs/network/SecureNet/include"
  "${SDK}/libs/network/Opds/include"
  "${SDK}/libs/network/CatalogList/include"
  "${SDK}/libs/network/JsonSax/include"
  "${UPSTREAM}/lib/expat"
  "${UPSTREAM}/lib/EpdFont"
  "${UPSTREAM}/lib/GfxRenderer"
  "${UPSTREAM}/lib/Utf8"
  "${UPSTREAM}/lib/Memory"
  "${UPSTREAM}/lib/Serialization"
  "${UPSTREAM}/lib/MiniBidi"
  "${UPSTREAM}/lib/InflateReader"
  "${UPSTREAM}/lib/uzlib/src"
  "${UPSTREAM}/lib/ImageOps/include"
  "${UPSTREAM}/lib/OtShaper"
  "${UPSTREAM}/lib/Epub"
  "${UPSTREAM}/lib/Epub/Epub"
  "${UPSTREAM}/lib/Epub/Epub/parsers"
  "${UPSTREAM}/lib/Epub/Epub/css"
  "${UPSTREAM}/lib/Epub/Epub/blocks"
  "${UPSTREAM}/lib/Epub/Epub/converters"
  "${UPSTREAM}/lib/Epub/Epub/hyphenation"
  "${UPSTREAM}/lib/Logging"
  "${UPSTREAM}/lib/miniz/src"
  "${UPSTREAM}/lib/miniz/third_party"
  "${UPSTREAM}/lib/Fnv1a"
  "${UPSTREAM}/lib/FsHelpers"
  "${UPSTREAM}/lib/ZipFile"
  "${UPSTREAM}/lib/XmlParserUtils"
  "${UPSTREAM}/lib/AsciiText"
  "${UPSTREAM}/lib/I18n"
  "${UPSTREAM}/lib/LibraryIndex"
  "${UPSTREAM}/lib/Txt"
  "${UPSTREAM}/lib/Xtc"
  "${UPSTREAM}/lib/DeviceSecret"
  "${UPSTREAM}/lib/CoverToBmpConverter"
  "${UPSTREAM}/lib/BmpToBmpConverter"
  "${UPSTREAM}/lib/GifToBmpConverter"
  "${UPSTREAM}/lib/JpegToBmpConverter"
  "${UPSTREAM}/lib/PngToBmpConverter"
  "${UPSTREAM}/lib/GifSupport"
  "${UPSTREAM}/lib/expat"
  "${UPSTREAM}/lib/HttpHeader"
  "${UPSTREAM}/lib/TrustedTime"
  "${UPSTREAM}/lib/BlePageTurner/include"
  "${UPSTREAM}/lib/BlePageTurner/src"
  # MultiTouchGestureMath.h (classifyPinch/classifyRotation) used by nativePinch
  "${SDK}/libs/hardware/InputManager/src"
  "${UPSTREAM}/lib/JsonParser"
  "${UPSTREAM}/lib/KOReaderSync"
  "${CMAKE_CURRENT_SOURCE_DIR}/third_party/PNGdec/src"
  "${CMAKE_CURRENT_SOURCE_DIR}/third_party/JPEGDEC/src"
  "${CMAKE_CURRENT_SOURCE_DIR}/third_party/AnimatedGIF/src"
  "${CMAKE_CURRENT_SOURCE_DIR}/third_party/ArduinoJson/src"
  "${CMAKE_CURRENT_SOURCE_DIR}/third_party/QRCode/src"
)

if(NOT DEFINED CROSSPOINT_VERSION)
  set(CROSSPOINT_VERSION "2.2.1-android")
endif()
set(CROSSPOINT_VERSION_VALUE "${CROSSPOINT_VERSION}")

set(CP_DEFINES
  # Device profile: the Xteink X4 Pro (the firmware's own upstream env:x4pro).
  # It is the 800x480 + touch + PSRAM profile: page prerendering, full-height
  # grayscale planes and vector (TTF/OTF) fonts are compiled for it.
  FREEINK_DEVICE_X4PRO=1
  BOARD_HAS_PSRAM=1
  # Upstream's env:x4pro also enables USB Mass Storage; on Android raw USB-MSC
  # is not available, so the firmware's File Transfer -> USB Drive entry shows
  # the Android MTP instructions (public /sdcard/CrossPoint) instead of being
  # missing from the menu (see UsbDriveActivity CROSSPOINT_ANDROID branch).
  FREEINK_CAP_USB_MSC=1
  # Must match the GitHub release tag (and app versionName) so the OTA check
  # (OtaUpdater::isUpdateNewer) sees the installed build as current. Gradle
  # passes -DCROSSPOINT_VERSION=<versionName>; this default is for standalone
  # CMake builds.
  CROSSPOINT_VERSION="${CROSSPOINT_VERSION_VALUE}"
  ENABLE_SERIAL_LOG
  LOG_LEVEL=2
  XML_GE=0
  XML_CONTEXT_BYTES=0
  DESTRUCTOR_CLOSES_FILE=1
  USE_UTF8_LONG_NAMES=1
  FREEINK_UI_COMPONENT_STYLE=0
  CROSSPOINT_EMULATED=1
  CROSSPOINT_ANDROID=1
  # Touch (FREEINK_CAP_TOUCH) is not forced: the X4 Pro profile selects the
  # GT911 touch configuration, so the firmware's touch UI (tap zones, list
  # rows, toolbar buttons, on-screen keyboard, edge light swipes) is compiled
  # from the device profile itself, exactly as upstream's x4pro env does.
  # Runtime vector fonts (TTF/OTF) via the SDK's FreeInkFont engine: upstream
  # platformio.ini always sets these two FreeType module options.
  FREEINK_FONT_ENABLE_AUTOHINT=1
  FREEINK_FONT_ENABLE_CFF=1
  # LCP content protection uses the host's already-linked miniz inflate (the
  # same flag upstream's platformio.ini sets for device builds).
  CONTENT_EXTERNAL_MINIZ=1
  # 16-level gray UI (the Metalio E-Ink4-Plus capability): the firmware draws
  # screens as an anti-aliased 16-shade frame (HalDisplay::displayGray16Image;
  # the Android host expands it to true 16-level RGB565).
  CROSSPOINT_GRAY_UI=1
  # Metalio-style scaled touch UI: 1.2x layout size + hi-res icon artwork from
  # the X4 Pro profile (BoardConfig::DEFAULT_DEVICE.uiScale), finger-sized on a phone.
  CROSSPOINT_UI_SCALE=1
  CROSSPOINT_HIRES_UI_ICONS=1
  # Third-party image decoders: same limits the upstream PlatformIO build sets.
  PNG_MAX_BUFFERED_PIXELS=16416
  MAX_WIDTH=3072
  ALLOWS_UNALIGNED=1
  # ArduinoJson: firmware passes Arduino String objects to/from JSON.
  ARDUINOJSON_ENABLE_ARDUINO_STRING=1
  ARDUINOJSON_ENABLE_ARDUINO_STREAM=1
  ARDUINOJSON_ENABLE_ARDUINO_PRINT=1
  ARDUINOJSON_ENABLE_STD_STRING=1
  ARDUINOJSON_ENABLE_STD_STREAM=1
)

# ---- CrossPoint core: renderer, fonts, utilities ----------------------------
file(GLOB GFX_SOURCES "${UPSTREAM}/lib/GfxRenderer/*.cpp")
file(GLOB EPD_SOURCES "${UPSTREAM}/lib/EpdFont/*.cpp")
file(GLOB UTF8_SOURCES "${UPSTREAM}/lib/Utf8/*.cpp")
file(GLOB OTSHAPER_SOURCES "${UPSTREAM}/lib/OtShaper/*.cpp")
file(GLOB IMAGEOPS_SOURCES "${UPSTREAM}/lib/ImageOps/src/*.cpp")
file(GLOB MEMORY_SOURCES "${UPSTREAM}/lib/Memory/*.cpp")
file(GLOB INFLATE_SOURCES "${UPSTREAM}/lib/InflateReader/*.cpp")
file(GLOB MINIBIDI_SOURCES "${UPSTREAM}/lib/MiniBidi/*.cpp")

# ---- CrossPoint EPUB engine -------------------------------------------------
file(GLOB EPUB_TOP_SOURCES "${UPSTREAM}/lib/Epub/*.cpp")
file(GLOB_RECURSE EPUB_SOURCES "${UPSTREAM}/lib/Epub/Epub/*.cpp")
file(GLOB ZIP_SOURCES "${UPSTREAM}/lib/ZipFile/*.cpp")
file(GLOB FSHELPERS_SOURCES "${UPSTREAM}/lib/FsHelpers/*.cpp")
file(GLOB FNV_SOURCES "${UPSTREAM}/lib/Fnv1a/*.cpp")
file(GLOB ASCII_SOURCES "${UPSTREAM}/lib/AsciiText/*.cpp")
file(GLOB XMLUTIL_SOURCES "${UPSTREAM}/lib/XmlParserUtils/*.cpp")
file(GLOB SERIALIZATION_SOURCES "${UPSTREAM}/lib/Serialization/*.cpp")
file(GLOB LIBINDEX_SOURCES "${UPSTREAM}/lib/LibraryIndex/*.cpp")
file(GLOB TXT_SOURCES "${UPSTREAM}/lib/Txt/*.cpp")
file(GLOB I18N_SOURCES "${UPSTREAM}/lib/I18n/*.cpp")
# I18nKeys.h / I18nStrings.cpp are generated from lib/I18n/translations/*.yaml
# by the upstream script, exactly as the PlatformIO pre-build hook does.
file(GLOB XTC_SOURCES "${UPSTREAM}/lib/Xtc/*.cpp" "${UPSTREAM}/lib/Xtc/Xtc/*.cpp")
find_package(Python3 COMPONENTS Interpreter)
if(Python3_FOUND)
  execute_process(COMMAND "${Python3_EXECUTABLE}" "${UPSTREAM}/scripts/gen_i18n.py"
                          "${UPSTREAM}/lib/I18n/translations" "${UPSTREAM}/lib/I18n"
                  RESULT_VARIABLE I18N_RESULT OUTPUT_QUIET ERROR_QUIET)
  # The web UI (HTML/JS/CSS/SVG) is embedded as gzipped byte arrays; the
  # upstream hook regenerates src/network/html/**.generated.h. Needs PyYAML.
  if(NOT EXISTS "${UPSTREAM}/src/network/html/FilesPageHtml.generated.h")
    execute_process(COMMAND "${Python3_EXECUTABLE}" "${UPSTREAM}/scripts/build_html.py"
                    WORKING_DIRECTORY "${UPSTREAM}"
                    RESULT_VARIABLE HTML_RESULT OUTPUT_QUIET ERROR_QUIET)
    if(NOT HTML_RESULT EQUAL 0)
      message(WARNING "build_html.py failed: web UI headers are missing (python -m pip install pyyaml)")
    endif()
  endif()
endif()

# The upstream checkout must exist (scripts/setup-upstream.ps1) and be patched.
if(NOT EXISTS "${UPSTREAM}/src/main.cpp")
  message(FATAL_ERROR "upstream/ is missing: run scripts/setup-upstream.ps1 first")
endif()

# ---- Firmware UI: the upstream activities, components and app services.
# Everything under upstream/src except the ESP32 entry point, the ESP-only
# platform stubs and the four ESP OTA/flash modules that have no Android
# equivalent (replaced by native/src/ota_stub.cpp).
file(GLOB_RECURSE APP_SOURCES "${UPSTREAM}/src/*.cpp")
list(FILTER APP_SOURCES EXCLUDE REGEX "/main\\.cpp$")
list(FILTER APP_SOURCES EXCLUDE REGEX "/src/platform/")
list(FILTER APP_SOURCES EXCLUDE REGEX "/src/network/(FirmwareFlasher|OtaBootSwitch|LcpDevice)\\.cpp$")
# BLE page turner: Runtime.cpp + the Android BLE radio port (ble_radio_android.cpp
# over BleBridge.java). The SDK NimBLE SdkRadio.cpp and the NoRadio.cpp stub are
# not compiled on Android.
file(GLOB BLETURNER_SOURCES "${UPSTREAM}/lib/BlePageTurner/src/*.cpp")
list(FILTER BLETURNER_SOURCES EXCLUDE REGEX "/(NoRadio|SdkRadio)\\.cpp$")
file(GLOB JSONPARSER_SOURCES "${UPSTREAM}/lib/JsonParser/*.cpp")
file(GLOB TRUSTEDTIME_SOURCES "${UPSTREAM}/lib/TrustedTime/*.cpp")
file(GLOB HTTPHEADER_SOURCES "${UPSTREAM}/lib/HttpHeader/*.cpp")
file(GLOB KOREADERSYNC_SOURCES "${UPSTREAM}/lib/KOReaderSync/*.cpp")
# FreeInkFont vector font engine (TTF/OTF): the FreeType amalgam wrappers
# (C) plus the SDK's FtFont/Gpos/Gsub/TtfFont consumers. Enabled by
# CROSSPOINT_VECTOR_FONTS (BOARD_HAS_PSRAM).
file(GLOB FREETYPE_SOURCES "${SDK}/libs/font/FreeInkFont/src/freetype/*.c")
file(GLOB FREEINKFONT_SOURCES "${SDK}/libs/font/FreeInkFont/src/*.cpp")
# SDK JSON/OPDS/catalog parsers used by the firmware's OPDS browser and plugins.
file(GLOB JSONSAX_SOURCES "${SDK}/libs/network/JsonSax/src/*.cpp")
file(GLOB OPDS_SOURCES "${SDK}/libs/network/Opds/src/*.cpp")
file(GLOB CATALOGLIST_SOURCES "${SDK}/libs/network/CatalogList/src/*.cpp")

add_library(crosspoint SHARED
  # Android host entry + HAL + runtime shims
  src/app.cpp
  src/android_runtime.cpp
  src/serial_shim.cpp
  src/freertos_shim.cpp
  src/content_crypto_android.cpp
  src/wifi_bridge.cpp
  src/wifi_client.cpp
  src/secure_client_android.cpp
  src/webserver_impl.cpp
  src/websocket_server.cpp
  src/mdns_responder.cpp
  src/dns_server.cpp
  src/ota_stub.cpp
  src/apk_install_android.cpp
  src/storage_bridge_android.cpp
  src/ble_radio_android.cpp
  hal/HalDisplay.cpp
  hal/HalStorage.cpp
  hal/HalGPIO.cpp
  hal/HalMemory.cpp
  hal/HalClock.cpp
  hal/HalPowerManager.cpp
  hal/HalSystem.cpp
  hal/HalTiltSensor.cpp
  hal/HalFrontlight.cpp
  hal/HalHaptics.cpp
  # Upstream firmware UI and services
  ${APP_SOURCES}
  ${BLETURNER_SOURCES}
  ${JSONPARSER_SOURCES}
  ${TRUSTEDTIME_SOURCES}
  ${HTTPHEADER_SOURCES}
  ${KOREADERSYNC_SOURCES}
  ${JSONSAX_SOURCES}
  ${OPDS_SOURCES}
  ${CATALOGLIST_SOURCES}
  "${CMAKE_CURRENT_SOURCE_DIR}/third_party/QRCode/src/qrcode.c"
  # SDK UI widgets used by the firmware's own activities/themes.
  "${SDK}/libs/ui/FreeInkUI/src/FreeInkUI.cpp"
  # SecureNet's SecureClient is replaced by the Android TLS implementation in
  # src/secure_client_android.cpp (javax.net.ssl SSLSocket via JNI).
  # Freestanding LCP license parsing (hashing only; decryption is not available).
  # LCP DRM: the SDK's ProtectedBook + license parsing/decryption, on top of
  # content_crypto_android.cpp (JCA via CryptoBridge.java) instead of wolfSSL.
  "${SDK}/libs/book/ContentProtection/src/LcpLicense.cpp"
  "${SDK}/libs/book/ContentProtection/src/ProtectedBook.cpp"
  "${SDK}/libs/book/ContentProtection/src/Zip.cpp"
  # CrossPoint core
  ${GFX_SOURCES}
  ${EPD_SOURCES}
  ${UTF8_SOURCES}
  ${OTSHAPER_SOURCES}
  ${IMAGEOPS_SOURCES}
  ${MEMORY_SOURCES}
  ${INFLATE_SOURCES}
  ${MINIBIDI_SOURCES}
  "${UPSTREAM}/lib/MiniBidi/minibidi.c"
  "${UPSTREAM}/lib/uzlib/src/tinflate.c"
  src/uzlib_checksums.c
  "${SDK}/libs/font/FreeInkFont/src/FontAlloc.c"
  ${FREETYPE_SOURCES}
  ${FREEINKFONT_SOURCES}
  # EPUB engine + archives + XML
  ${EPUB_TOP_SOURCES}
  ${EPUB_SOURCES}
  ${ZIP_SOURCES}
  ${FSHELPERS_SOURCES}
  ${FNV_SOURCES}
  ${ASCII_SOURCES}
  ${XMLUTIL_SOURCES}
  ${SERIALIZATION_SOURCES}
  ${LIBINDEX_SOURCES}
  "${UPSTREAM}/lib/miniz/src/InflateStream.cpp"
  "${UPSTREAM}/lib/miniz/src/miniz_impl.c"
  ${TXT_SOURCES}
  ${I18N_SOURCES}
  ${XTC_SOURCES}
  "${UPSTREAM}/lib/expat/xmlparse.c"
  "${UPSTREAM}/lib/expat/xmltok.c"
  "${UPSTREAM}/lib/expat/xmlrole.c"
  "${UPSTREAM}/lib/Epub/ContentProtection.cpp"
  "${UPSTREAM}/lib/Epub/BookKey.cpp"
  src/device_secret.cpp
  "${UPSTREAM}/lib/CoverToBmpConverter/CoverToBmpConverter.cpp"
  "${UPSTREAM}/lib/CoverToBmpConverter/CoverGrayCopy.cpp"
  "${UPSTREAM}/lib/BmpToBmpConverter/BmpToBmpConverter.cpp"
  "${UPSTREAM}/lib/GifToBmpConverter/GifToBmpConverter.cpp"
  "${UPSTREAM}/lib/JpegToBmpConverter/JpegToBmpConverter.cpp"
  "${UPSTREAM}/lib/PngToBmpConverter/PngToBmpConverter.cpp"
  # Third-party image decoders (same pins as upstream platformio.ini)
  "${CMAKE_CURRENT_SOURCE_DIR}/third_party/PNGdec/src/PNGdec.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/third_party/PNGdec/src/adler32.c"
  "${CMAKE_CURRENT_SOURCE_DIR}/third_party/PNGdec/src/crc32.c"
  "${CMAKE_CURRENT_SOURCE_DIR}/third_party/PNGdec/src/infback.c"
  "${CMAKE_CURRENT_SOURCE_DIR}/third_party/PNGdec/src/inffast.c"
  "${CMAKE_CURRENT_SOURCE_DIR}/third_party/PNGdec/src/inflate.c"
  "${CMAKE_CURRENT_SOURCE_DIR}/third_party/PNGdec/src/inftrees.c"
  "${CMAKE_CURRENT_SOURCE_DIR}/third_party/PNGdec/src/zutil.c"
  "${CMAKE_CURRENT_SOURCE_DIR}/third_party/JPEGDEC/src/JPEGDEC.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/third_party/AnimatedGIF/src/AnimatedGIF.cpp"
)

# AnimatedGIF pulls in <Arduino.h> (millis/delay) only when ARDUINO is defined;
# tell that third-party file it is on an Arduino-compatible runtime.
set_source_files_properties(
  "${CMAKE_CURRENT_SOURCE_DIR}/third_party/AnimatedGIF/src/AnimatedGIF.cpp"
  PROPERTIES COMPILE_DEFINITIONS "ARDUINO=10812")

target_include_directories(crosspoint PRIVATE ${CP_INCLUDES})
target_compile_definitions(crosspoint PRIVATE ${CP_DEFINES})
target_compile_options(crosspoint PRIVATE
  -Wno-unused-parameter -Wno-sign-compare -Wno-missing-field-initializers
  -Wno-deprecated-declarations -Wno-c++11-narrowing -Wno-unused-variable
  -Wno-unused-but-set-variable -Wno-unknown-warning-option -Wno-deprecated-builtins)
target_link_libraries(crosspoint PRIVATE jnigraphics android log)
