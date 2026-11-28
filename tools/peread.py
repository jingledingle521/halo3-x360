"""Read bytes of a linked PE image by virtual address.   peread.py <pe> <va> <length>   |   peread.py <pe> sections"""
import struct, sys


class PE:
    def __init__(self, path):
        self.d = open(path, "rb").read()
        e = struct.unpack_from("<I", self.d, 0x3C)[0]
        n = struct.unpack_from("<H", self.d, e + 6)[0]
        opt = struct.unpack_from("<H", self.d, e + 20)[0]
        self.base = struct.unpack_from("<I", self.d, e + 24 + 28)[0]
        self.sections = []
        o = e + 24 + opt
        for i in range(n):
            name = self.d[o:o + 8].rstrip(b"\0").decode()
            vsize, va, rsize, raw = struct.unpack_from("<IIII", self.d, o + 8)
            flags = struct.unpack_from("<I", self.d, o + 36)[0]
            self.sections.append((name, va, vsize, raw, rsize, flags))
            o += 40

    def read(self, va, n):
        rva = va - self.base
        for name, sva, vsize, raw, rsize, flags in self.sections:
            if sva <= rva < sva + max(vsize, rsize):
                off = rva - sva
                data = self.d[raw + off: raw + min(off + n, rsize)] if off < rsize else b""
                return data + b"\0" * (n - len(data))
        return None


if __name__ == "__main__":
    pe = PE(sys.argv[1])
    if sys.argv[2] == "sections":
        for s in pe.sections:
            print("%-8s va %08x vsize %08x raw %08x rsize %08x flags %08x" % ((s[0], pe.base + s[1]) + s[2:]))
    else:
        print(pe.read(int(sys.argv[2], 16), int(sys.argv[3], 16)).hex())
