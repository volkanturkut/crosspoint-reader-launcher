#!/usr/bin/env python3
"""Build a passphrase-protected Readium LCP (basic profile) EPUB for testing
the firmware's LCP path.

    python tools/make_lcp_epub.py books/time-machine.epub lcp-book.epub "s3cret" \
        [--epub-out lcp-book.lcpl.epub] [--license lcp-book.lcpl] [--provider URL]

What it produces (LCP basic profile, as implemented by the SDK's LcpLicense.cpp):
  * every text resource (xhtml/html/css/opf/ncx/xml/svg) is AES-256-CBC
    encrypted with a random 32-byte content key, each entry prefixed with its
    16-byte IV, stored uncompressed (LCP: "decrypt-only, no inflate");
  * META-INF/encryption.xml lists them (aes256-cbc, Compression Method="0",
    OriginalLength);
  * META-INF/license.lcpl (and optionally a standalone .lcpl) holds the license:
      user_key    = SHA-256(passphrase)              (basic profile, no transform)
      key_check   = AES-256-CBC(user_key, license id)
      content_key = AES-256-CBC(user_key, 32-byte key)
    each blob = base64(IV || ciphertext) with PKCS#7 padding.

The reader verifies the passphrase via key_check, decrypts the content key with
user_key and stores it (device-wrapped) as <book>.key; resources are decrypted
on read.
"""
import argparse
import base64
import json
import os
import sys
import uuid
import zipfile

from cryptography.hazmat.primitives import padding
from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes

TEXT_EXT = (".xhtml", ".html", ".htm", ".css", ".opf", ".ncx", ".xml", ".svg")


def aes_cbc(key: bytes, data: bytes, iv: bytes) -> bytes:
    padder = padding.PKCS7(128).padder()
    padded = padder.update(data) + padder.finalize()
    enc = Cipher(algorithms.AES(key), modes.CBC(iv)).encryptor()
    return enc.update(padded) + enc.finalize()


def blob(user_key: bytes, plaintext: bytes) -> str:
    iv = os.urandom(16)
    return base64.b64encode(iv + aes_cbc(user_key, plaintext, iv)).decode("ascii")


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("input_epub")
    ap.add_argument("output_epub")
    ap.add_argument("passphrase")
    ap.add_argument("--license", help="also write the standalone license.lcpl here")
    ap.add_argument("--provider", default="http://127.0.0.1:8099/lcp")
    ap.add_argument("--hint", default="Enter the passphrase")
    ap.add_argument("--rights-end", default="2099-01-01T00:00:00Z")
    args = ap.parse_args()

    passphrase = args.passphrase.encode("utf-8")
    user_key = __import__("hashlib").sha256(passphrase).digest()
    content_key = os.urandom(32)
    license_id = "urn:uuid:" + str(uuid.uuid4())

    license_doc = {
        "id": license_id,
        "issued": "2026-01-01T00:00:00Z",
        "updated": "2026-01-01T00:00:00Z",
        "provider": args.provider,
        "encryption": {
            "profile": "http://readium.org/lcp/basic-profile",
            "content_key": {
                "algorithm": "http://www.w3.org/2001/04/xmlenc#aes256-cbc",
                "encrypted_value": blob(user_key, content_key),
            },
            "user_key": {
                "algorithm": "http://www.w3.org/2001/04/xmlenc#sha256",
                "key_check": blob(user_key, license_id.encode("utf-8")),
                "text_hint": args.hint,
            },
        },
        "rights": {"end": args.rights_end, "print": 10, "copy": 10},
    }
    license_json = json.dumps(license_doc, indent=2)

    src = zipfile.ZipFile(args.input_epub, "r")
    enc_entries = []  # (uri, original_len)
    out = zipfile.ZipFile(args.output_epub, "w", zipfile.ZIP_STORED)

    def write_entry(name: str, data: bytes) -> None:
        zi = zipfile.ZipInfo(name, date_time=(2026, 1, 1, 0, 0, 0))
        zi.compress_type = zipfile.ZIP_STORED
        zi.external_attr = 0o644 << 16
        out.writestr(zi, data)

    for info in src.infolist():
        name = info.filename
        if name.endswith("/"):
            continue
        data = src.read(name)
        lower = name.lower()
        is_text = lower.endswith(TEXT_EXT) and not name.startswith("META-INF/") and name != "mimetype"
        if is_text:
            iv = os.urandom(16)
            enc = iv + aes_cbc(content_key, data, iv)
            write_entry(name, enc)
            enc_entries.append((name, len(data)))
        else:
            write_entry(name, data)

    enc_xml = ['<?xml version="1.0" encoding="UTF-8"?>',
               '<encryption xmlns="urn:oasis:names:tc:opendocument:xmlns:container" '
               'xmlns:enc="http://www.w3.org/2001/04/xmlenc#" xmlns:ds="http://www.w3.org/2000/09/xmldsig#">']
    for uri, orig_len in enc_entries:
        enc_xml.append('  <enc:EncryptedData>')
        enc_xml.append('    <enc:EncryptionMethod Algorithm="http://www.w3.org/2001/04/xmlenc#aes256-cbc"/>')
        enc_xml.append('    <ds:KeyInfo><ds:RetrievalMethod URI="license.lcpl#/encryption/content_key" '
                       'Type="http://www.w3.org/2001/04/xmlenc#EncryptedKey"/></ds:KeyInfo>')
        enc_xml.append('    <enc:CipherData><enc:CipherReference URI="%s"/></enc:CipherData>' % uri)
        enc_xml.append('    <enc:EncryptionProperties><enc:EncryptionProperty>'
                       '<Compression Method="0" OriginalLength="%d"/>'
                       '</enc:EncryptionProperty></enc:EncryptionProperties>' % orig_len)
        enc_xml.append('  </enc:EncryptedData>')
    enc_xml.append('</encryption>')
    write_entry("META-INF/encryption.xml", ("\n".join(enc_xml) + "\n").encode("utf-8"))
    write_entry("META-INF/license.lcpl", license_json.encode("utf-8"))
    out.close()
    src.close()

    if args.license:
        with open(args.license, "w", encoding="utf-8") as f:
            f.write(license_json)
    print("wrote %s: %d resources encrypted (AES-256-CBC), license id %s"
          % (args.output_epub, len(enc_entries), license_id))
    return 0


if __name__ == "__main__":
    sys.exit(main())
