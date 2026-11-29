"""Where this build's .data is larger than retail's: per name, retail size against ours, and data only this build has.

  data_diff.py [count]

Sizes are distances to the next symbol: retail from retail-names.tsv (and the @address annotations), ours from the
final link map. The console fits the game's image beside its fixed 423 MiB block with little to spare: retail's image
is 18.26 MB, and each megabyte more comes out of what Direct3D can allocate at start-up (found 2026-11-29: the first
console run of the portable build stopped in D3DVertexBuffer_Lock on a buffer that could not be allocated).
"""
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
count = int(sys.argv[1]) if len(sys.argv) > 1 else 30

retail_addr = {}
for line in list(open(os.path.join(ROOT, "upstream/metadata/judge-inputs/retail-names.tsv"), encoding="latin-1"))[1:]:
    f = line.rstrip("\n").split("\t")
    if len(f) >= 7 and f[6]:
        retail_addr.setdefault(f[6], int(f[0], 16))
ANNOT = re.compile(r"//\s*@address\s+0x([0-9a-fA-F]+)\s+(\S+)")
for d, _, files in os.walk(os.path.join(ROOT, "upstream/tu")):
    for fn in files:
        if fn.endswith(".cpp"):
            for m in ANNOT.finditer(open(os.path.join(d, fn), encoding="utf-8", errors="replace").read()):
                retail_addr.setdefault(m.group(2), int(m.group(1), 16))
R_LO, R_HI = 0x720000, 0x720000 + 0xABB000          # retail .data (10.73 MB)
starts = sorted(set(a for a in retail_addr.values() if R_LO <= a < R_HI)) + [R_HI]
import bisect
def retail_size(name):
    a = retail_addr.get(name)
    if a is None and name.startswith("?"):
        a = retail_addr.get(name[1:].split("@")[0])
    if a is None or not (R_LO <= a < R_HI):
        return None
    i = bisect.bisect_right(starts, a)
    return starts[i] - a

row = re.compile(r"^\s*([0-9a-f]{4}):([0-9a-f]{8})\s+(\S+)\s+([0-9a-f]{8})\s+(f\s+)?(?:i\s+)?(\S+)")
syms = []
for line in open(os.path.join(ROOT, "build/link/pass2.map"), encoding="latin-1"):
    m = row.match(line)
    if m:
        syms.append((int(m.group(4), 16), m.group(3), m.group(6), bool(m.group(5))))
syms.sort()
O_LO, O_HI = 0x82720000, 0x82720000 + int(11.66 * 2**20)
grown, only = [], []
for (va, name, obj, func), nxt in zip(syms, syms[1:]):
    if not (O_LO <= va < O_HI) or func:
        continue
    size = nxt[0] - va
    r = retail_size(name)
    if r is None:
        only.append((size, name, obj))
    elif size > r:
        grown.append((size - r, size, r, name, obj))
grown.sort(reverse=True)
only.sort(reverse=True)
print("grown: %.2f MB in %d names" % (sum(g[0] for g in grown) / 2**20, len(grown)))
for g in grown[:count]:
    print("  +%8d  %9d <- %9d  %-60s %s" % (g[0], g[1], g[2], g[3][:60], g[4]))
print("only here (no retail address): %.2f MB in %d names" % (sum(o[0] for o in only) / 2**20, len(only)))
for o in only[:count]:
    print("   %9d  %-60s %s" % (o[0], o[1][:60], o[2]))
