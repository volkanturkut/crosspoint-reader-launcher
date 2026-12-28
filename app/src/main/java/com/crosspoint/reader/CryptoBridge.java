package com.crosspoint.reader;

import android.util.Log;

import java.math.BigInteger;
import java.security.KeyFactory;
import java.security.MessageDigest;
import java.security.PrivateKey;
import java.security.PublicKey;
import java.security.SecureRandom;
import java.security.spec.NamedParameterSpec;
import java.security.spec.PKCS8EncodedKeySpec;
import java.security.spec.XECPrivateKeySpec;
import java.security.spec.XECPublicKeySpec;

import javax.crypto.Cipher;
import javax.crypto.KeyAgreement;
import javax.crypto.Mac;
import javax.crypto.spec.GCMParameterSpec;
import javax.crypto.spec.IvParameterSpec;
import javax.crypto.spec.SecretKeySpec;

/**
 * Crypto primitives for the firmware's LCP (Readium LCP) content protection,
 * implemented on Android's JCA/Conscrypt (the same primitives upstream runs on
 * wolfSSL). Called from native/src/content_crypto_android.cpp through JNI; all
 * binary values cross JNI as byte[] arrays. Methods return null (or -1) when a
 * primitive fails.
 */
public class CryptoBridge {
    private static final String TAG = "CrossPointCrypto";
    private static final SecureRandom RNG = new SecureRandom();

    private CryptoBridge() {}

    // ---- symmetric ----------------------------------------------------------

    static byte[] aesCbcDecrypt(byte[] key, byte[] iv, byte[] data) {
        try {
            Cipher c = Cipher.getInstance("AES/CBC/NoPadding");
            c.init(Cipher.DECRYPT_MODE, new SecretKeySpec(key, "AES"), new IvParameterSpec(iv));
            return c.doFinal(data);
        } catch (Throwable t) {
            Log.w(TAG, "aesCbcDecrypt failed: " + t);
            return null;
        }
    }

    static byte[] aesCbcEncrypt(byte[] key, byte[] iv, byte[] data) {
        try {
            Cipher c = Cipher.getInstance("AES/CBC/NoPadding");
            c.init(Cipher.ENCRYPT_MODE, new SecretKeySpec(key, "AES"), new IvParameterSpec(iv));
            return c.doFinal(data);
        } catch (Throwable t) {
            Log.w(TAG, "aesCbcEncrypt failed: " + t);
            return null;
        }
    }

    static byte[] aesGcmDecrypt(byte[] key, byte[] iv, byte[] data, byte[] tag) {
        try {
            Cipher c = Cipher.getInstance("AES/GCM/NoPadding");
            c.init(Cipher.DECRYPT_MODE, new SecretKeySpec(key, "AES"), new GCMParameterSpec(tag.length * 8, iv));
            byte[] all = new byte[data.length + tag.length];
            System.arraycopy(data, 0, all, 0, data.length);
            System.arraycopy(tag, 0, all, data.length, tag.length);
            return c.doFinal(all);
        } catch (Throwable t) {
            Log.w(TAG, "aesGcmDecrypt failed: " + t);
            return null;
        }
    }

    /** AES-GCM with additional authenticated data. Returns ciphertext || tag (16 bytes) or null. */
    static byte[] aesGcmEncrypt(byte[] key, byte[] iv, byte[] data, byte[] aad) {
        try {
            Cipher c = Cipher.getInstance("AES/GCM/NoPadding");
            c.init(Cipher.ENCRYPT_MODE, new SecretKeySpec(key, "AES"), new GCMParameterSpec(128, iv));
            if (aad != null && aad.length > 0) c.updateAAD(aad);
            return c.doFinal(data);
        } catch (Throwable t) {
            Log.w(TAG, "aesGcmEncrypt failed: " + t);
            return null;
        }
    }

    /**
     * AES-GCM decrypt with AAD. `all` is ciphertext || 16-byte tag; returns the
     * plaintext or null when authentication fails.
     */
    static byte[] aesGcmDecryptWithAad(byte[] key, byte[] iv, byte[] all, byte[] aad) {
        try {
            Cipher c = Cipher.getInstance("AES/GCM/NoPadding");
            c.init(Cipher.DECRYPT_MODE, new SecretKeySpec(key, "AES"), new GCMParameterSpec(128, iv));
            if (aad != null && aad.length > 0) c.updateAAD(aad);
            return c.doFinal(all);
        } catch (Throwable t) {
            Log.w(TAG, "aesGcmDecryptWithAad failed: " + t);
            return null;
        }
    }

    // ---- hashes / KDFs ------------------------------------------------------

    static byte[] sha1(byte[] data) {
        try {
            return MessageDigest.getInstance("SHA-1").digest(data);
        } catch (Throwable t) {
            return null;
        }
    }

    static byte[] sha256(byte[] data) {
        try {
            return MessageDigest.getInstance("SHA-256").digest(data);
        } catch (Throwable t) {
            return null;
        }
    }

    // HKDF-SHA256 (RFC 5869) with an empty salt: extract + expand, as LCP uses it.
    static byte[] hkdfSha256(byte[] ikm, byte[] info, int outLen) {
        try {
            Mac mac = Mac.getInstance("HmacSHA256");
            mac.init(new SecretKeySpec(new byte[32], "HmacSHA256"));  // salt = 32 zero bytes
            byte[] prk = mac.doFinal(ikm);
            mac.init(new SecretKeySpec(prk, "HmacSHA256"));
            byte[] out = new byte[outLen];
            byte[] t = new byte[0];
            int pos = 0;
            int counter = 1;
            while (pos < outLen) {
                mac.reset();
                mac.update(t);
                if (info != null) mac.update(info);
                mac.update((byte) counter);
                t = mac.doFinal();
                int n = Math.min(t.length, outLen - pos);
                System.arraycopy(t, 0, out, pos, n);
                pos += n;
                counter++;
            }
            return out;
        } catch (Throwable t) {
            Log.w(TAG, "hkdf failed: " + t);
            return null;
        }
    }

    // ---- RSA ----------------------------------------------------------------

    /** Raw RSA private-key operation (no padding): outLen bytes or null. */
    static byte[] rsaPrivateRaw(byte[] pkcs8Der, byte[] in, int outLen) {
        try {
            PrivateKey key = KeyFactory.getInstance("RSA").generatePrivate(new PKCS8EncodedKeySpec(pkcs8Der));
            Cipher c = Cipher.getInstance("RSA/ECB/NoPadding");
            c.init(Cipher.DECRYPT_MODE, key);
            byte[] out = c.doFinal(in);
            if (out.length == outLen) return out;
            if (out.length < outLen) {
                // Some engines strip leading zero bytes; the raw op is modulus-sized.
                byte[] padded = new byte[outLen];
                System.arraycopy(out, 0, padded, outLen - out.length, out.length);
                return padded;
            }
            return null;
        } catch (Throwable t) {
            Log.w(TAG, "rsaPrivateRaw failed: " + t);
            return null;
        }
    }

    // ---- X25519 (RFC 7748, little-endian raw keys as LCP uses) --------------

    static byte[] x25519Public(byte[] priv) {
        try {
            // Public key = X25519(priv, 9): the standard base point.
            byte[] base = new byte[32];
            base[0] = 9;
            return x25519Shared(priv, base);
        } catch (Throwable t) {
            Log.w(TAG, "x25519Public failed: " + t);
            return null;
        }
    }

    static byte[] x25519Shared(byte[] priv, byte[] peerPub) {
        try {
            KeyFactory kf = KeyFactory.getInstance("XDH");
            PrivateKey pk = kf.generatePrivate(new XECPrivateKeySpec(NamedParameterSpec.X25519, priv));
            PublicKey pub = kf.generatePublic(new XECPublicKeySpec(NamedParameterSpec.X25519, toBigInt(peerPub)));
            KeyAgreement ka = KeyAgreement.getInstance("XDH");
            ka.init(pk);
            ka.doPhase(pub, true);
            return ka.generateSecret();
        } catch (Throwable t) {
            Log.w(TAG, "x25519Shared failed: " + t);
            return null;
        }
    }

    private static BigInteger toBigInt(byte[] littleEndian) {
        byte[] be = new byte[littleEndian.length];
        for (int i = 0; i < littleEndian.length; i++) be[i] = littleEndian[littleEndian.length - 1 - i];
        return new BigInteger(1, be);
    }

    static byte[] randomBytes(int len) {
        byte[] b = new byte[len];
        RNG.nextBytes(b);
        return b;
    }
}
