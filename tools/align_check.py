"""List data the retail image kept 16-byte aligned that this build's link does not.

  align_check.py [pass2.map]

The console's vector loads and stores (lvx / stvx, __lvx / __stvx) ignore the low four address bits: on data that is not
16-byte aligned they read and write the 16 bytes around it, silently. The PC port emulates them with unaligned accesses,
so a definition the PC branches give no alignment works there and breaks here (found: g_object_node_orientation_scratch,
8 bytes off, made every object's default node matrix garbage). Retail addresses come from the `// @address` annotations
in upstream/tu and from retail-names.tsv; this build's addresses from the final link map.
"""
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
REPO = os.path.join(ROOT, "upstream")
MAP = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, "build", "link", "pass2.map")

retail = {}
for line in list(open(os.path.join(REPO, "metadata", "judge-inputs", "retail-names.tsv"), encoding="latin-1"))[1:]:
    f = line.rstrip("\n").split("\t")
    if len(f) >= 7 and f[6]:
        retail.setdefault(f[6], int(f[0], 16))
ANNOT = re.compile(r"//\s*@address\s+0x([0-9a-fA-F]+)\s+(\S+)")
for d, _, files in os.walk(os.path.join(REPO, "tu")):
    for fn in files:
        if fn.endswith(".cpp"):
            for m in ANNOT.finditer(open(os.path.join(d, fn), encoding="utf-8", errors="replace").read()):
                retail.setdefault(m.group(2), int(m.group(1), 16))

ROW = re.compile(r"^\s*([0-9a-f]{4}):([0-9a-f]{8})\s+(\S+)\s+([0-9a-f]{8})\s+(f\s+)?(\S+)")
bad = []
for line in open(MAP, encoding="latin-1"):
    m = ROW.match(line)
    if not m or m.group(5):          # functions ("f") are not data
        continue
    name, va, obj = m.group(3), int(m.group(4), 16), m.group(6)
    rva = retail.get(name)
    if rva is None and name.startswith("?") and "@@3" in name:
        rva = retail.get(name[1:].split("@")[0])
    if rva is None or rva < 0x10000 or rva % 16 or va < 0x82000000:
        continue
    if va % 16:
        bad.append((name, rva, va, obj))
for name, rva, va, obj in sorted(bad, key=lambda b: b[3]):
    print("%-60s retail 0x%06x  here 0x%08x (+%d)  %s" % (name, rva, va, va % 16, obj))
print("%d data names aligned in retail and not here" % len(bad))
