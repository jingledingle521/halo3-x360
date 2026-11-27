"""Decrypt and expand an Xbox 360 XEX2 (basic compression) into its mapped PE image, indexed by RVA.
Python port of the repo's port/tools/xex2pe (same key handling and block layout).
  xex2pe.py <default.xex> <default.pe>
"""
import struct
import sys

from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes

RETAIL_KEY = bytes([0x20, 0xB1, 0x85, 0xA5, 0x9D, 0x28, 0xFD, 0xC3, 0x40, 0x58, 0x3F, 0xBB, 0x08, 0x96, 0xBF, 0x91])
DEVKIT_KEY = bytes(16)


def be32(b, o):
    return struct.unpack_from(">I", b, o)[0]


def be16(b, o):
    return struct.unpack_from(">H", b, o)[0]


def main():
    xex = open(sys.argv[1], "rb").read()
    if xex[:4] != b"XEX2":
        raise SystemExit("not an XEX2 file")
    pe_offset, security, count = be32(xex, 8), be32(xex, 0x10), be32(xex, 0x14)
    headers = {be32(xex, 0x18 + 8 * i): be32(xex, 0x1C + 8 * i) for i in range(count)}
    format_off = headers.get(0x3FF)
    if format_off is None:
        raise SystemExit("missing file format header")
    fmt_size, encryption, compression = be32(xex, format_off), be16(xex, format_off + 4), be16(xex, format_off + 6)
    if compression != 1:
        raise SystemExit("compression type %d not supported (expected basic = 1)" % compression)
    raw = xex[pe_offset:]
    raw = raw[:len(raw) // 16 * 16]
    file_key = xex[security + 0x150:security + 0x160]
    blocks = [(be32(xex, format_off + 8 + 8 * i), be32(xex, format_off + 12 + 8 * i)) for i in range((fmt_size - 8) // 8)]
    for key in ((RETAIL_KEY, DEVKIT_KEY) if encryption == 1 else (None,)):
        payload = raw
        if key is not None:
            session = Cipher(algorithms.AES(key), modes.ECB()).decryptor().update(file_key)
            payload = Cipher(algorithms.AES(session), modes.CBC(bytes(16))).decryptor().update(raw)
        image = bytearray(sum(d + z for d, z in blocks))
        src = dst = 0
        ok = True
        for d, z in blocks:
            if src + d > len(payload):
                ok = False
                break
            image[dst:dst + d] = payload[src:src + d]
            src += d
            dst += d + z
        if ok and image[:2] == b"MZ":
            open(sys.argv[2], "wb").write(image)
            print("xex2pe: wrote %s (%d bytes)" % (sys.argv[2], len(image)))
            # Facts the 360 build wants to see: image base, entry, title id.
            base = be32(xex, security + 0x110)
            print("image base 0x%08X  entry 0x%08X  load size 0x%X" % (base, headers.get(0x10100, 0), be32(xex, security + 4)))
            ei = headers.get(0x40006)
            if ei:
                print("title id %08X" % be32(xex, ei + 12))
            return
    raise SystemExit("decryption did not produce a valid MZ/PE image")


main()
