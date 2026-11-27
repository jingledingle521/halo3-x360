"""Check a linked image against what gen.py meant to put in it.

  verify.py IMAGE.exe IMAGE.map CHECKS.tsv

For every generated datum: its bytes in the image equal the retail bytes it was built from, every pointer in it holds
the final address of the symbol it was aimed at, and every pool name sits at its retail offset inside the pool.
Also checks every function stub: it loads its own name and branches to x360_stub_called.
"""
import re
import struct
import sys

image_path, map_path, checks_path = sys.argv[1:4]
im = open(image_path, "rb").read()
pe = struct.unpack_from("<I", im, 0x3C)[0]
nsec = struct.unpack_from("<H", im, pe + 6)[0]
opt = struct.unpack_from("<H", im, pe + 20)[0]
base = struct.unpack_from("<I", im, pe + 24 + 28)[0]
sections = [struct.unpack_from("<IIII", im, pe + 24 + opt + 40 * i + 8) for i in range(nsec)]


def read(va, n):
    rva = va - base
    for vsize, sva, rsize, raw in sections:
        if sva <= rva < sva + max(vsize, rsize):
            data = im[raw + rva - sva:raw + rva - sva + n] if rva - sva < rsize else b""
            return data.ljust(n, b"\0")
    return None


addr = {}
for line in open(map_path, encoding="latin-1"):
    m = re.match(r"\s[0-9a-f]{4}:[0-9a-f]{8}\s+(\S+)\s+([0-9a-f]{8})\s", line)
    if m:
        addr.setdefault(m.group(1), int(m.group(2), 16))

counts = {"ptr": 0, "bytes": 0, "at": 0, "stub": 0}
bad = []
for line in open(checks_path, encoding="latin-1"):
    f = line.rstrip("\n").split("\t")
    kind, sym = f[0], f[1]
    if sym not in addr:
        bad.append("%s: not in the map" % sym)
        continue
    if kind == "ptr":
        off, target, disp = int(f[2]), f[3], int(f[4])
        if target not in addr:
            bad.append("%s+0x%x: target %s not in the map" % (sym, off, target))
            continue
        got = struct.unpack(">I", read(addr[sym] + off, 4))[0]
        want = (addr[target] + disp) & 0xFFFFFFFF
        if got != want:
            bad.append("%s+0x%x: 0x%08x, expected %s+0x%x = 0x%08x" % (sym, off, got, target, disp, want))
    elif kind == "bytes":
        want = bytes.fromhex(f[3])
        skip = {int(x) for x in f[4].split(",")} if len(f) > 4 and f[4] else set()
        got = read(addr[sym], len(want))
        for i in range(len(want)):
            if got[i] != want[i] and not any(s <= i < s + 4 for s in (i - 3, i - 2, i - 1, i) if s in skip):
                bad.append("%s+0x%x: byte 0x%02x, retail 0x%02x" % (sym, i, got[i], want[i]))
                break
    elif kind == "at":
        if addr[sym] != addr[f[3]] + int(f[4]):
            bad.append("%s: at 0x%08x, expected %s+0x%x" % (sym, addr[sym], f[3], int(f[4])))
    counts[kind] += 1

# Stubs: lis r3 / addi r3 / b, the name string matching the symbol, the branch landing on x360_stub_called.
manifest = checks_path.replace("checks.tsv", "manifest.tsv")
for line in open(manifest, encoding="latin-1"):
    f = line.rstrip("\n").split("\t")
    if f[0] != "stub":
        continue
    name = f[1]
    if name not in addr:
        bad.append("stub %s: not in the map" % name)
        continue
    hi, lo, br = struct.unpack(">3I", read(addr[name], 12))
    text = ((hi & 0xFFFF) << 16) + ((lo & 0xFFFF) ^ 0x8000) - 0x8000
    s = read(text & 0xFFFFFFFF, len(name) + 1)
    li = br & 0x03FFFFFC
    li -= (1 << 26) if li & 0x02000000 else 0
    if hi >> 16 != 0x3C60 or lo >> 16 != 0x3863 or br >> 26 != 18 or br & 3:
        bad.append("stub %s: unexpected instructions" % name)
    elif s is None or s != name.encode("latin-1") + b"\0":
        bad.append("stub %s: name string does not match" % name)
    elif addr[name] + 8 + li != addr.get("x360_stub_called"):
        bad.append("stub %s: branch does not reach x360_stub_called" % name)
    counts["stub"] += 1

print("checked: %d pointers, %d data blocks, %d pool names, %d stubs" % (counts["ptr"], counts["bytes"], counts["at"], counts["stub"]))
print("failures: %d" % len(bad))
for b in bad[:25]:
    print("  " + b)
sys.exit(1 if bad else 0)
