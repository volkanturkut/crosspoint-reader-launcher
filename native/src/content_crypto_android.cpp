// Android crypto backend for the firmware's LCP content protection
// (freeink::content::Crypto, upstream's wolfSSL on ESP32). Every primitive is
// forwarded to CryptoBridge.java (JCA/Conscrypt). The API intentionally matches
// upstream's WolfsslCrypto so the firmware's ContentProtection code links
// unchanged; the stub shim/WolfsslCrypto.h is not used.
#include <Crypto.h>
#include <WolfsslCrypto.h>  // native/shim: the class whose primitives this file implements
#include <android/log.h>
#include <jni.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace freeink {
namespace content {

namespace {
JavaVM* g_cryptoVm = nullptr;
jclass g_cryptoClass = nullptr;
jmethodID g_aesCbcDecrypt = nullptr;
jmethodID g_aesCbcEncrypt = nullptr;
jmethodID g_aesGcmDecrypt = nullptr;
jmethodID g_aesGcmEncrypt = nullptr;
jmethodID g_aesGcmDecryptAad = nullptr;
jmethodID g_sha1 = nullptr;
jmethodID g_sha256 = nullptr;
jmethodID g_hkdf = nullptr;
jmethodID g_rsaPrivateRaw = nullptr;
jmethodID g_x25519Shared = nullptr;
jmethodID g_x25519Public = nullptr;

JNIEnv* cryptoEnv(bool& detach) {
  detach = false;
  if (!g_cryptoVm) return nullptr;
  JNIEnv* env = nullptr;
  const jint st = g_cryptoVm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6);
  if (st == JNI_EDETACHED) {
    if (g_cryptoVm->AttachCurrentThread(&env, nullptr) != JNI_OK) return nullptr;
    detach = true;
  } else if (st != JNI_OK) {
    return nullptr;
  }
  return env;
}

jbyteArray toJbytes(JNIEnv* env, const uint8_t* data, size_t len) {
  jbyteArray a = env->NewByteArray(static_cast<jsize>(len));
  if (a && len) env->SetByteArrayRegion(a, 0, static_cast<jsize>(len), reinterpret_cast<const jbyte*>(data));
  return a;
}

// Copies the Java byte[] result into out; returns the number of bytes copied or -1.
int takeJbytes(JNIEnv* env, jbyteArray a, uint8_t* out, size_t outCap) {
  if (!a) return -1;
  const jsize n = env->GetArrayLength(a);
  if (n < 0 || static_cast<size_t>(n) > outCap) {
    env->DeleteLocalRef(a);
    return -1;
  }
  if (n) env->GetByteArrayRegion(a, 0, n, reinterpret_cast<jbyte*>(out));
  env->DeleteLocalRef(a);
  return n;
}
}  // namespace

void setCryptoBridgeVm(void* vm) { g_cryptoVm = static_cast<JavaVM*>(vm); }

void initCryptoBridgeJni(void* envPtr) {
  JNIEnv* env = static_cast<JNIEnv*>(envPtr);
  if (!env || g_cryptoClass) return;
  jclass local = env->FindClass("com/crosspoint/reader/CryptoBridge");
  if (!local) {
    env->ExceptionClear();
    __android_log_print(ANDROID_LOG_WARN, "CrossPointCrypto", "CryptoBridge class not found");
    return;
  }
  g_cryptoClass = static_cast<jclass>(env->NewGlobalRef(local));
  env->DeleteLocalRef(local);
  g_aesCbcDecrypt = env->GetStaticMethodID(g_cryptoClass, "aesCbcDecrypt", "([B[B[B)[B");
  g_aesCbcEncrypt = env->GetStaticMethodID(g_cryptoClass, "aesCbcEncrypt", "([B[B[B)[B");
  g_aesGcmDecrypt = env->GetStaticMethodID(g_cryptoClass, "aesGcmDecrypt", "([B[B[B[B)[B");
  g_aesGcmEncrypt = env->GetStaticMethodID(g_cryptoClass, "aesGcmEncrypt", "([B[B[B[B)[B");
  g_aesGcmDecryptAad = env->GetStaticMethodID(g_cryptoClass, "aesGcmDecryptWithAad", "([B[B[B[B)[B");
  g_sha1 = env->GetStaticMethodID(g_cryptoClass, "sha1", "([B)[B");
  g_sha256 = env->GetStaticMethodID(g_cryptoClass, "sha256", "([B)[B");
  g_hkdf = env->GetStaticMethodID(g_cryptoClass, "hkdfSha256", "([B[BI)[B");
  g_rsaPrivateRaw = env->GetStaticMethodID(g_cryptoClass, "rsaPrivateRaw", "([B[BI)[B");
  g_x25519Shared = env->GetStaticMethodID(g_cryptoClass, "x25519Shared", "([B[B)[B");
  g_x25519Public = env->GetStaticMethodID(g_cryptoClass, "x25519Public", "([B)[B");
  if (env->ExceptionCheck()) {
    env->ExceptionClear();
    g_cryptoClass = nullptr;
    __android_log_print(ANDROID_LOG_WARN, "CrossPointCrypto", "CryptoBridge methods not found");
  }
}

// Crypto base defaults (rsaGenerate, rsaPublicEncrypt, rsaPrivateSignRaw,
// pkcs12Extract, ...) come from Crypto.h; only the pure virtual methods need
// definitions here.

int32_t WolfsslCrypto::rsaPrivateRaw(const uint8_t* pkcs8Der, size_t pkcs8Len, const uint8_t* in, size_t inLen,
                                     uint8_t* out, size_t outCap) {
  bool detach = false;
  JNIEnv* env = cryptoEnv(detach);
  if (!env) return -1;
  int32_t result = -1;
  jbyteArray a = toJbytes(env, pkcs8Der, pkcs8Len);
  jbyteArray b = toJbytes(env, in, inLen);
  jbyteArray r = static_cast<jbyteArray>(
      env->CallStaticObjectMethod(g_cryptoClass, g_rsaPrivateRaw, a, b, static_cast<jint>(outCap)));
  if (env->ExceptionCheck()) {
    env->ExceptionClear();
  } else if (r) {
    const jsize n = env->GetArrayLength(r);
    if (static_cast<size_t>(n) == outCap) {
      env->GetByteArrayRegion(r, 0, n, reinterpret_cast<jbyte*>(out));
      result = n;
    }
    env->DeleteLocalRef(r);
  }
  if (a) env->DeleteLocalRef(a);
  if (b) env->DeleteLocalRef(b);
  if (detach) g_cryptoVm->DetachCurrentThread();
  if (result < 0) lastError = "rsaPrivateRaw failed";
  return result;
}

namespace {
bool cbcCrypt(jmethodID method, const uint8_t* key, size_t keyLen, const uint8_t iv[16], const uint8_t* in,
              size_t len, uint8_t* out, std::string& err) {
  bool detach = false;
  JNIEnv* env = cryptoEnv(detach);
  if (!env) {
    err = "no JNI";
    return false;
  }
  jbyteArray jk = toJbytes(env, key, keyLen);
  jbyteArray ji = toJbytes(env, iv, 16);
  jbyteArray jd = toJbytes(env, in, len);
  jbyteArray r = static_cast<jbyteArray>(env->CallStaticObjectMethod(g_cryptoClass, method, jk, ji, jd));
  bool ok = false;
  if (env->ExceptionCheck()) {
    env->ExceptionClear();
  } else if (r && env->GetArrayLength(r) == static_cast<jsize>(len)) {
    env->GetByteArrayRegion(r, 0, static_cast<jsize>(len), reinterpret_cast<jbyte*>(out));
    ok = true;
  }
  if (r) env->DeleteLocalRef(r);
  if (jk) env->DeleteLocalRef(jk);
  if (ji) env->DeleteLocalRef(ji);
  if (jd) env->DeleteLocalRef(jd);
  if (detach) g_cryptoVm->DetachCurrentThread();
  if (!ok) err = "AES-CBC failed";
  return ok;
}
}  // namespace

bool WolfsslCrypto::aes128CbcDecrypt(const uint8_t key[16], const uint8_t iv[16], const uint8_t* in, size_t len,
                                     uint8_t* out) {
  return cbcCrypt(g_aesCbcDecrypt, key, 16, iv, in, len, out, lastError);
}

bool WolfsslCrypto::aes256CbcDecrypt(const uint8_t key[32], const uint8_t iv[16], const uint8_t* in, size_t len,
                                     uint8_t* out) {
  return cbcCrypt(g_aesCbcDecrypt, key, 32, iv, in, len, out, lastError);
}

bool WolfsslCrypto::aes128CbcEncrypt(const uint8_t key[16], const uint8_t iv[16], const uint8_t* in, size_t len,
                                     uint8_t* out) {
  return cbcCrypt(g_aesCbcEncrypt, key, 16, iv, in, len, out, lastError);
}

bool WolfsslCrypto::aes256GcmDecrypt(const uint8_t key[32], const uint8_t iv[12], const uint8_t* in, size_t len,
                                     const uint8_t tag[16], uint8_t* out) {
  bool detach = false;
  JNIEnv* env = cryptoEnv(detach);
  if (!env) return false;
  jbyteArray jk = toJbytes(env, key, 32);
  jbyteArray ji = toJbytes(env, iv, 12);
  jbyteArray jd = toJbytes(env, in, len);
  jbyteArray jt = toJbytes(env, tag, 16);
  jbyteArray r = static_cast<jbyteArray>(env->CallStaticObjectMethod(g_cryptoClass, g_aesGcmDecrypt, jk, ji, jd, jt));
  bool ok = false;
  if (env->ExceptionCheck()) {
    env->ExceptionClear();
  } else if (r && env->GetArrayLength(r) == static_cast<jsize>(len)) {
    env->GetByteArrayRegion(r, 0, static_cast<jsize>(len), reinterpret_cast<jbyte*>(out));
    ok = true;
  }
  if (r) env->DeleteLocalRef(r);
  if (jk) env->DeleteLocalRef(jk);
  if (ji) env->DeleteLocalRef(ji);
  if (jd) env->DeleteLocalRef(jd);
  if (jt) env->DeleteLocalRef(jt);
  if (detach) g_cryptoVm->DetachCurrentThread();
  if (!ok) lastError = "AES-GCM failed";
  return ok;
}

bool WolfsslCrypto::x25519MakeKey(uint8_t priv[32], uint8_t pub[32]) {
  randomBytes(priv, 32);
  priv[0] &= 248;
  priv[31] &= 127;
  priv[31] |= 64;
  return x25519PublicKey(priv, pub);
}

bool WolfsslCrypto::x25519PublicKey(const uint8_t priv[32], uint8_t pub[32]) {
  bool detach = false;
  JNIEnv* env = cryptoEnv(detach);
  if (!env) return false;
  jbyteArray jp = toJbytes(env, priv, 32);
  jbyteArray r = static_cast<jbyteArray>(env->CallStaticObjectMethod(g_cryptoClass, g_x25519Public, jp));
  const bool ok = takeJbytes(env, r, pub, 32) == 32;
  if (jp) env->DeleteLocalRef(jp);
  if (detach) g_cryptoVm->DetachCurrentThread();
  if (!ok) lastError = "x25519Public failed";
  return ok;
}

bool WolfsslCrypto::x25519SharedSecret(const uint8_t priv[32], const uint8_t peerPub[32], uint8_t out[32]) {
  bool detach = false;
  JNIEnv* env = cryptoEnv(detach);
  if (!env) return false;
  jbyteArray jp = toJbytes(env, priv, 32);
  jbyteArray jq = toJbytes(env, peerPub, 32);
  jbyteArray r = static_cast<jbyteArray>(env->CallStaticObjectMethod(g_cryptoClass, g_x25519Shared, jp, jq));
  const bool ok = takeJbytes(env, r, out, 32) == 32;
  if (jp) env->DeleteLocalRef(jp);
  if (jq) env->DeleteLocalRef(jq);
  if (detach) g_cryptoVm->DetachCurrentThread();
  if (!ok) lastError = "x25519SharedSecret failed";
  return ok;
}

bool WolfsslCrypto::hkdfSha256(const uint8_t* ikm, size_t ikmLen, const uint8_t* info, size_t infoLen, uint8_t* out,
                               size_t outLen) {
  bool detach = false;
  JNIEnv* env = cryptoEnv(detach);
  if (!env) return false;
  jbyteArray ji = toJbytes(env, ikm, ikmLen);
  jbyteArray jf = info && infoLen ? toJbytes(env, info, infoLen) : nullptr;
  jbyteArray r = static_cast<jbyteArray>(
      env->CallStaticObjectMethod(g_cryptoClass, g_hkdf, ji, jf, static_cast<jint>(outLen)));
  const bool ok = takeJbytes(env, r, out, outLen) == static_cast<int>(outLen);
  if (ji) env->DeleteLocalRef(ji);
  if (jf) env->DeleteLocalRef(jf);
  if (detach) g_cryptoVm->DetachCurrentThread();
  if (!ok) lastError = "hkdf failed";
  return ok;
}

void WolfsslCrypto::sha1(const uint8_t* data, size_t len, uint8_t out[20]) {
  bool detach = false;
  JNIEnv* env = cryptoEnv(detach);
  if (!env) return;
  jbyteArray jd = toJbytes(env, data, len);
  jbyteArray r = static_cast<jbyteArray>(env->CallStaticObjectMethod(g_cryptoClass, g_sha1, jd));
  takeJbytes(env, r, out, 20);
  if (jd) env->DeleteLocalRef(jd);
  if (detach) g_cryptoVm->DetachCurrentThread();
}

void WolfsslCrypto::sha256(const uint8_t* data, size_t len, uint8_t out[32]) {
  bool detach = false;
  JNIEnv* env = cryptoEnv(detach);
  if (!env) return;
  jbyteArray jd = toJbytes(env, data, len);
  jbyteArray r = static_cast<jbyteArray>(env->CallStaticObjectMethod(g_cryptoClass, g_sha256, jd));
  takeJbytes(env, r, out, 32);
  if (jd) env->DeleteLocalRef(jd);
  if (detach) g_cryptoVm->DetachCurrentThread();
}

// SHA-256 for the wolfSSL shim (BookKey.cpp key derivation).
void androidSha256(const uint8_t* data, size_t len, uint8_t out[32]) {
  bool detach = false;
  JNIEnv* env = cryptoEnv(detach);
  if (!env) return;
  jbyteArray jd = toJbytes(env, data, len);
  jbyteArray r = static_cast<jbyteArray>(env->CallStaticObjectMethod(g_cryptoClass, g_sha256, jd));
  takeJbytes(env, r, out, 32);
  if (jd) env->DeleteLocalRef(jd);
  if (detach) g_cryptoVm->DetachCurrentThread();
}

// AES-CBC (no padding) returning the number of bytes written (len) or -1.
int androidAesCbc(bool encrypt, const uint8_t* key, int keyLen, const uint8_t iv[16], const uint8_t* in, size_t len,
                  uint8_t* out) {
  std::string err;
  return cbcCrypt(encrypt ? g_aesCbcEncrypt : g_aesCbcDecrypt, key, static_cast<size_t>(keyLen), iv, in, len, out,
                  err)
             ? static_cast<int>(len)
             : -1;
}

// ---- AES-GCM with AAD for the wolfSSL shim used by BookKey.cpp (per-book key file).
// enc out (keyLen+16 bytes) or dec out (len bytes) via jca; returns true on success.
bool androidAesGcm(bool encrypt, const uint8_t key[32], const uint8_t iv[12], const uint8_t* aad, size_t aadLen,
                   const uint8_t* in, size_t inLen, uint8_t* out, size_t outLen) {
  bool detach = false;
  JNIEnv* env = cryptoEnv(detach);
  if (!env || !g_aesGcmEncrypt) return false;
  jbyteArray jk = toJbytes(env, key, 32);
  jbyteArray ji = toJbytes(env, iv, 12);
  jbyteArray jd = toJbytes(env, in, inLen);
  jbyteArray ja = aad && aadLen ? toJbytes(env, aad, aadLen) : nullptr;
  jbyteArray r = static_cast<jbyteArray>(env->CallStaticObjectMethod(g_cryptoClass,
                                                                     encrypt ? g_aesGcmEncrypt : g_aesGcmDecryptAad,
                                                                     jk, ji, jd, ja));
  bool ok = false;
  if (env->ExceptionCheck()) {
    env->ExceptionClear();
  } else if (r && env->GetArrayLength(r) == static_cast<jsize>(outLen)) {
    env->GetByteArrayRegion(r, 0, static_cast<jsize>(outLen), reinterpret_cast<jbyte*>(out));
    ok = true;
  }
  if (r) env->DeleteLocalRef(r);
  if (jk) env->DeleteLocalRef(jk);
  if (ji) env->DeleteLocalRef(ji);
  if (jd) env->DeleteLocalRef(jd);
  if (ja) env->DeleteLocalRef(ja);
  if (detach) g_cryptoVm->DetachCurrentThread();
  return ok;
}

void WolfsslCrypto::randomBytes(uint8_t* out, size_t len) {
  FILE* f = std::fopen("/dev/urandom", "rb");
  if (f) {
    const size_t got = std::fread(out, 1, len, f);
    std::fclose(f);
    if (got == len) return;
  }
  for (size_t i = 0; i < len; i++) out[i] = static_cast<uint8_t>(rand());
}

}  // namespace content
}  // namespace freeink
