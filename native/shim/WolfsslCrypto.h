#pragma once
// Android crypto backend for the SDK's ContentProtection interface.
//
// Upstream uses wolfSSL on ESP32. The Android port ships no DRM/LCP support:
// hashing (SHA-1/SHA-256) and random bytes work, while the RSA/AES/X25519/PKCS
// primitives report failure. Screens that mention LCP compile and run, and the
// firmware's own error path handles unsupported operations.

#include <Crypto.h>

namespace freeink {
namespace content {

class WolfsslCrypto : public Crypto {
 public:
  WolfsslCrypto() = default;
  ~WolfsslCrypto() override = default;

  std::string lastError = "not supported on Android";

  int32_t rsaPrivateRaw(const uint8_t*, size_t, const uint8_t*, size_t, uint8_t*, size_t) override { return -1; }
  bool aes128CbcDecrypt(const uint8_t[16], const uint8_t[16], const uint8_t*, size_t, uint8_t*) override {
    return false;
  }
  bool aes256CbcDecrypt(const uint8_t[32], const uint8_t[16], const uint8_t*, size_t, uint8_t*) override {
    return false;
  }
  bool x25519MakeKey(uint8_t[32], uint8_t[32]) override { return false; }
  bool x25519SharedSecret(const uint8_t[32], const uint8_t[32], uint8_t[32]) override { return false; }
  bool hkdfSha256(const uint8_t*, size_t, const uint8_t*, size_t, uint8_t*, size_t) override { return false; }
  bool aes256GcmDecrypt(const uint8_t[32], const uint8_t[12], const uint8_t*, size_t, const uint8_t[16],
                        uint8_t*) override {
    return false;
  }

  void sha1(const uint8_t* data, size_t len, uint8_t out[20]) override;
  void sha256(const uint8_t* data, size_t len, uint8_t out[32]) override;

  bool rsaGenerate(RsaKeyPairDer*) override { return false; }
  bool rsaPublicEncrypt(const uint8_t*, size_t, const uint8_t*, size_t, uint8_t*, size_t, size_t*) override {
    return false;
  }
  bool rsaPrivateSignRaw(const uint8_t*, size_t, const uint8_t[20], uint8_t[128]) override { return false; }
  bool aes128CbcEncrypt(const uint8_t[16], const uint8_t[16], const uint8_t*, size_t, uint8_t*) override {
    return false;
  }
  bool pkcs12Extract(const uint8_t*, size_t, const std::string&, std::vector<uint8_t>*, std::vector<uint8_t>*) override {
    return false;
  }
  void randomBytes(uint8_t* out, size_t len) override;
};

}  // namespace content
}  // namespace freeink
