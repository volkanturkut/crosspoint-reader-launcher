// Android build of the firmware's ESP32 flashing / LCP device modules.
//
// OTA updates on ESP32 write the other OTA app partition and switch otadata;
// neither exists on a phone (app updates come from the Android package
// manager): the upstream OtaUpdater.cpp is compiled as-is, so the release
// check works over TLS, while installUpdate() finds no OTA partition and
// fails cleanly. LCP device enrollment needs the production release key and
// X25519; every entry point reports unsupported.
#include <FirmwareFlasher.h>
#include <LcpDevice.h>
#include <OtaBootSwitch.h>

// ---- ota_boot ----------------------------------------------------------------
namespace ota_boot {
uint32_t computeSeqCrc(uint32_t seq) {
  uint32_t crc = ~0u;
  for (int i = 0; i < 4; i++) {
    crc ^= (seq >> (8 * i)) & 0xFF;
    for (int b = 0; b < 8; b++) crc = (crc & 1) ? (0xEDB88320u ^ (crc >> 1)) : (crc >> 1);
  }
  return ~crc;
}
bool switchTo(const esp_partition_t*) { return false; }
}  // namespace ota_boot

// ---- firmware_flash ------------------------------------------------------------
namespace firmware_flash {
Result flashFromSdPath(const char*, ProgressCb, void*, bool) { return Result::NO_PARTITION; }
Result validateImageFile(const char*, size_t) { return Result::NO_PARTITION; }
const char* resultName(Result r) {
  switch (r) {
    case Result::OK: return "OK";
    case Result::NO_PARTITION: return "No OTA partition on this device";
    default: return "Failed";
  }
}
uint16_t runningPartitionChipId() { return 0xFFFF; }
}  // namespace firmware_flash

// ---- lcpdevice ---------------------------------------------------------------
namespace lcpdevice {
bool ensureEnrolled(std::string&, bool& notEnrollable) {
  notEnrollable = true;
  return false;
}
void forget() {}
bool unwrapContentKey(const std::string&, const std::string&, const std::string&, const std::string&, uint8_t[32]) {
  return false;
}
}  // namespace lcpdevice
