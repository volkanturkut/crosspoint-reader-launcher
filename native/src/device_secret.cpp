#include <DeviceSecret.h>
#include <HalStorage.h>

#include <cstdio>
#include <cstring>
#include <string>

namespace {
constexpr const char* kSecretPath = "/.crosspoint/device.secret";
}

bool deviceSecret(uint8_t (&out)[32]) {
  auto& storage = HalStorage::getInstance();
  std::string existing;
  if (storage.readFileToString("secret", kSecretPath, 64, existing) && existing.size() == 32) {
    std::memcpy(out, existing.data(), 32);
    return true;
  }
  // Derive a fresh secret from the stdio entropy source; stored on first use.
  FILE* f = std::fopen("/dev/urandom", "rb");
  if (!f) return false;
  const size_t got = std::fread(out, 1, 32, f);
  std::fclose(f);
  if (got != 32) return false;
  String content;
  content.concat(reinterpret_cast<const char*>(out), 32);
  storage.ensureDirectoryExists("/.crosspoint");
  storage.writeFile(kSecretPath, content);
  return true;
}
