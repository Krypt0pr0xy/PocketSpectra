#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Test packets for app/src/test/.../mesh: Meshtastic and MeshCore, built here on their own (Python,
the cryptography package) from the formats in the projects' sources. Prints "name hex" lines, which
are copied into MeshVectors.kt."""
import hashlib, hmac, struct
from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes

DEFAULT = bytes.fromhex("d4f1bb3a20290759f0bcffabcf4e6901")


def vi(v):
    o = b""
    v &= (1 << 64) - 1
    while True:
        o += bytes([(v & 127) | (128 if v > 127 else 0)])
        v >>= 7
        if not v:
            return o


def f(no, v):
    if isinstance(v, int):
        return vi(no << 3) + vi(v)
    if isinstance(v, float):
        return vi(no << 3 | 5) + struct.pack("<f", v)
    if isinstance(v, str):
        v = v.encode()
    return vi(no << 3 | 2) + vi(len(v)) + v


def fx(no, v):
    return vi(no << 3 | 5) + struct.pack("<i", v)


def mt(name, key, frm, to, pid, port, payload, hop_limit=3, hop_start=3, mqtt=0):
    d = f(1, port) + f(2, payload)
    if key:
        nonce = struct.pack("<QII", pid, frm, 0)
        e = Cipher(algorithms.AES(key), modes.CTR(nonce)).encryptor()
        d = e.update(d) + e.finalize()
    h = 0
    for b in name.encode() + key:
        h ^= b
    return struct.pack("<IIIBBBB", to, frm, pid, hop_limit | mqtt << 4 | hop_start << 5, h, 0, frm & 255) + d


def mc(route, typ, payload, path=b"", hsize=1, codes=b""):
    return bytes([typ << 2 | route]) + codes + bytes([(hsize - 1) << 6 | len(path) // hsize]) + path + payload


def grp(key, text, ts=1767100000):
    p = struct.pack("<IB", ts, 0) + text.encode()
    p += bytes(-len(p) % 16)
    e = Cipher(algorithms.AES(key[:16]), modes.ECB()).encryptor()
    c = e.update(p) + e.finalize()
    m = hmac.new(key.ljust(32, b"\0"), c, hashlib.sha256).digest()[:2]
    return hashlib.sha256(key).digest()[:1] + m + c


def out(n, b):
    print(n, b.hex())


ALL = 0xFFFFFFFF
A, B = 0xDA5E1234, 0x0BADCAFE
out("MT_TEXT", mt("LongFast", DEFAULT, A, ALL, 0x11223344, 1, "Hallo Mesh äöü".encode(), 2, 3))
user = f(1, "!da5e1234") + f(2, "Säntis Relais") + f(3, "SNT") + f(5, 43) + f(7, 2)
out("MT_NODE", mt("LongFast", DEFAULT, A, ALL, 0x11223345, 4, user))
pos = fx(1, int(47.2493e7)) + fx(2, int(9.3433e7)) + f(3, 2502) + f(23, 16)
out("MT_POSITION", mt("LongFast", DEFAULT, A, ALL, 0x11223346, 3, pos))
tel = fx(1, 1767100000) + f(2, f(1, 87) + f(2, 4.05) + f(3, 12.5))
out("MT_TELEMETRY", mt("LongFast", DEFAULT, A, ALL, 0x11223347, 67, tel))
out("MT_ENV", mt("LongFast", DEFAULT, A, ALL, 0x11223348, 67, fx(1, 1767100000) + f(3, f(1, 21.5) + f(2, 48.0) + f(3, 963.0))))
own = hashlib.sha256(b"secret").digest()
out("MT_OWN_KEY", own)
out("MT_OWN", mt("Wandern", own, B, ALL, 77, 1, b"nur fuer uns", mqtt=1))
v3 = DEFAULT[:15] + bytes([(DEFAULT[15] + 2) & 255])
out("MT_SIMPLE3", mt("Test", v3, B, A, 78, 1, b"Variante 3"))
out("MT_OPEN", mt("Offen", b"", B, ALL, 79, 1, b"ohne Schluessel"))
lora = f(1, 1) + f(2, 4) + f(7, 3)
link = f(1, f(2, bytes([1])) ) + f(1, f(2, own) + f(3, "Wandern")) + f(2, lora)
out("MT_LINK", link)
out("MT_LINK_OWN", f(1, f(2, own) + f(3, "Wandern")) + f(2, f(3, 125) + f(4, 10) + f(5, 5) + f(7, 3) + f(11, 2)))

PUB = bytes.fromhex("8b3387e9c5cdea6ac9e5edbaa115cd72")
out("MC_PUBLIC", mc(1, 5, grp(PUB, "Anna: Hallo, wer hört mich?"), bytes.fromhex("a1b2c3")))
tag = hashlib.sha256(b"#test").digest()[:16]
out("MC_TAG_KEY", tag)
out("MC_TAG", mc(0, 5, grp(tag, "Beat: Test 1"), bytes.fromhex("a1b2c3d4"), 2, bytes(4)))
k = hashlib.sha256(b"node").digest()
app = bytes([0x92]) + struct.pack("<ii", 47376900, 8541700) + "Zürich HB".encode()
out("MC_ADVERT", mc(1, 4, k + struct.pack("<I", 1767100000) + bytes(64) + app))
out("MC_DIRECT", mc(2, 2, bytes([0x55, k[0]]) + bytes(range(2 + 32)), bytes([1, 2])))
