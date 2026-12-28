#pragma once
// Android crypto backend for the SDK's ContentProtection interface (LCP).
//
// Upstream uses wolfSSL on ESP32. Here every primitive is forwarded to the
// phone's JCA/Conscrypt through CryptoBridge.java (see
// native/src/content_crypto_android.cpp): AES-CBC/GCM, SHA-1/256, HKDF, raw RSA
// and X25519 work, so passphrase-protected LCP books decrypt. The credential
// setup helpers (rsaGenerate, rsaPublicEncrypt, rsaPrivateSignRaw,
// pkcs12Extract) and the device-enrollment path stay unsupported.

#include <Crypto.h>

namespace freeink {
namespace content {

class WolfsslCrypto : public Crypto {
 public:
  WolfsslCrypto() = default;
  ~WolfsslCrypto() override = default;

  std::string lastError;

  int32_t rsaPrivateRaw(const uint8_t* pkcs8Der, size_t pkcs8Len, const uint8_t* in, size_t inLen, uint8_t* out,
                        size_t outCap) override;
  bool aes128CbcDecrypt(const uint8_t key[16], const uint8_t iv[16], const uint8_t* in, size_t len,
                        uint8_t* out) override;
  bool aes256CbcDecrypt(const uint8_t key[32], const uint8_t iv[16], const uint8_t* in, size_t len,
                        uint8_t* out) override;
  bool x25519MakeKey(uint8_t priv[32], uint8_t pub[32]) override;
  bool x25519SharedSecret(const uint8_t priv[32], const uint8_t peerPub[32], uint8_t out[32]) override;
  bool hkdfSha256(const uint8_t* ikm, size_t ikmLen, const uint8_t* info, size_t infoLen, uint8_t* out,
                  size_t outLen) override;
  bool aes256GcmDecrypt(const uint8_t key[32], const uint8_t iv[12], const uint8_t* in, size_t len,
                        const uint8_t tag[16], uint8_t* out) override;

  void sha1(const uint8_t* data, size_t len, uint8_t out[20]) override;
  void sha256(const uint8_t* data, size_t len, uint8_t out[32]) override;

  bool rsaGenerate(RsaKeyPairDer*) override { return false; }
  bool rsaPublicEncrypt(const uint8_t*, size_t, const uint8_t*, size_t, uint8_t*, size_t, size_t*) override {
    return false;
  }
  bool rsaPrivateSignRaw(const uint8_t*, size_t, const uint8_t[20], uint8_t[128]) override { return false; }
  bool aes128CbcEncrypt(const uint8_t key[16], const uint8_t iv[16], const uint8_t* in, size_t len,
                        uint8_t* out) override;
  bool pkcs12Extract(const uint8_t*, size_t, const std::string&, std::vector<uint8_t>*, std::vector<uint8_t>*) override {
    return false;
  }
  void randomBytes(uint8_t* out, size_t len) override;

 private:
  bool x25519PublicKey(const uint8_t priv[32], uint8_t pub[32]);
};

// JNI hooks (JNI_OnLoad in app.cpp).
void setCryptoBridgeVm(void* vm);
void initCryptoBridgeJni(void* env);

}  // namespace content
}  // namespace freeink
