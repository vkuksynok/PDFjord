"""Importing this lets pypdf read and write AES encrypted files with the AES
that is part of Windows, so the tests need no extra package."""
import ctypes
import os

import pypdf._encryption as enc

b = ctypes.WinDLL("bcrypt")


def aes(mode, key, iv, data, encrypt):
    alg, k, done = ctypes.c_void_p(), ctypes.c_void_p(), ctypes.c_ulong()
    text = lambda s: ctypes.c_wchar_p(s)  # noqa: E731
    assert b.BCryptOpenAlgorithmProvider(ctypes.byref(alg), text("AES"), None, 0) == 0
    name = "ChainingMode" + mode
    assert b.BCryptSetProperty(alg, text("ChainingMode"), text(name), len(name) * 2 + 2, 0) == 0
    assert b.BCryptGenerateSymmetricKey(alg, ctypes.byref(k), None, 0, key, len(key), 0) == 0
    out = ctypes.create_string_buffer(max(1, len(data)))
    start = ctypes.create_string_buffer(iv, 16) if iv else None
    f = b.BCryptEncrypt if encrypt else b.BCryptDecrypt
    status = f(k, data, len(data), None, start, 16 if iv else 0, out, len(data), ctypes.byref(done), 0)
    b.BCryptDestroyKey(k)
    b.BCryptCloseAlgorithmProvider(alg, 0)
    assert status == 0, hex(status & 0xFFFFFFFF)
    return out.raw[:done.value]


class CryptAES(enc.CryptAES):
    def __init__(self, key):
        self.key = key

    def encrypt(self, data):
        iv, pad = os.urandom(16), 16 - len(data) % 16
        return iv + aes("CBC", self.key, iv, data + bytes([pad]) * pad, True)

    def decrypt(self, data, *, strict=True):
        if len(data) <= 16:
            return b""
        plain = aes("CBC", self.key, data[:16], data[16:], False)
        return plain[:-plain[-1]]


enc.CryptAES = CryptAES
enc.aes_cbc_encrypt = lambda key, iv, data: aes("CBC", key, iv, data, True)
enc.aes_cbc_decrypt = lambda key, iv, data: aes("CBC", key, iv, data, False)
enc.aes_ecb_encrypt = lambda key, data: aes("ECB", key, None, data, True)
enc.aes_ecb_decrypt = lambda key, data: aes("ECB", key, None, data, False)
