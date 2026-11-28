"""Disassemble part of the owner's retail image with the XDK's dumper, for reading what a missing function does.

  disasm.py <rva or name> [size]

A name is looked up in upstream's address metadata; its size comes from retail-names.tsv when known. Branch targets
and absolute addresses are annotated with the names the metadata has for them.
"""
import os
import re
import struct
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import coff

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
REPO = os.environ.get("HALO3_REPO", os.path.join(ROOT, "upstream"))
XDK = os.environ.get("XDK_DIR", "E:/xdk360/XDK")
BASE = 0x82000000

image = open(os.path.join(ROOT, "retail", "default.pe"), "rb").read()
names, sizes = {}, {}
for line in list(open(os.path.join(REPO, "metadata/judge-inputs/retail-names.tsv"), encoding="latin-1"))[1:]:
    f = line.rstrip("\n").split("\t")
    if len(f) >= 7 and f[6]:
        names.setdefault(int(f[0], 16), f[7] or f[6])
        sizes[int(f[0], 16)] = int(f[1])
        names.setdefault(("raw", f[6]), int(f[0], 16))
        names.setdefault(("raw", f[7]), int(f[0], 16))
for line in list(open(os.path.join(REPO, "metadata/matching/data-owners.tsv"), encoding="latin-1"))[1:]:
    f = line.rstrip("\n").split("\t")
    if len(f) >= 6 and f[5] == "0" and f[4]:
        names.setdefault(int(f[0], 16) - BASE, f[4])

arg = sys.argv[1]
rva = int(arg, 16) if re.fullmatch(r"(0x)?[0-9a-fA-F]+", arg) else names.get(("raw", arg))
if rva is None:
    raise SystemExit("no retail address known for " + arg)
if rva >= BASE:
    rva -= BASE
size = int(sys.argv[2], 0) if len(sys.argv) > 2 else sizes.get(rva, 0x80)

obj = coff.Coff()
obj.section(".text", coff.TEXT_FLAGS, image[rva:rva + size], align=4)
tmp = os.path.join(tempfile.mkdtemp(), "f.obj")
obj.write(tmp)
out = subprocess.run([XDK + "/techpreview/jul12compiler/bin/win32/link.exe", "/dump", "/disasm:nobytes", tmp],
                     capture_output=True, text=True, env=dict(os.environ, MSYS_NO_PATHCONV="1")).stdout
print("; %s at rva 0x%06x, %d bytes" % (names.get(rva, "?"), rva, size))
high = {}
for line in out.splitlines():
    m = re.match(r"\s+([0-9A-F]{8}):\s+(\S+)\s*(.*)", line)
    if not m:
        continue
    off, op, args = int(m.group(1), 16), m.group(2), m.group(3)
    note = ""
    word = struct.unpack_from(">I", image, rva + off)[0]
    if word >> 26 == 18:   # b / bl
        li = word & 0x03FFFFFC
        li -= (1 << 26) if li & 0x02000000 else 0
        target = rva + off + li
        note = "-> %s" % names.get(target, "0x%06x" % target) if not (rva <= target < rva + size) else "-> +0x%x" % (target - rva)
        args = re.sub(r"[0-9A-F]{8}$", "", args).strip()
    elif word >> 26 == 15 and (word >> 16) & 31 == 0:   # lis
        high[(word >> 21) & 31] = (word & 0xFFFF) << 16
    elif word >> 26 in (14, 32, 34, 36, 38, 40, 42, 44, 48, 50, 52, 54) and ((word >> 16) & 31) in high:
        addr = (high[(word >> 16) & 31] + ((word & 0xFFFF) ^ 0x8000) - 0x8000) & 0xFFFFFFFF
        if BASE <= addr < BASE + len(image):
            note = "= 0x%08x %s" % (addr, names.get(addr - BASE, ""))
    print("  +%03x  %-8s %-28s %s" % (off, op, args, note))
