"""Largest data in this build's image against the retail sizes of the same names (the console's memory budget).

  data_sizes.py [count]

Sizes here: the distance to the next symbol in the final link map (build/link/pass2.map), for the .data section
(initialized and zero-initialized data). Retail sizes: retail-names.tsv. Rows: size here, retail size (or "-"), name,
object. The image has to fit beside the game's fixed 444 MB block in the console's 512 MB with the heap and Direct3D:
the retail image is 18.26 MB, and every megabyte over it comes out of what Direct3D can allocate at start-up.
"""
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
count = int(sys.argv[1]) if len(sys.argv) > 1 else 40

retail = {}
for line in list(open(os.path.join(ROOT, "upstream/metadata/judge-inputs/retail-names.tsv"), encoding="latin-1"))[1:]:
    f = line.rstrip("\n").split("\t")
    if len(f) >= 7 and f[6] and f[1].isdigit():
        retail.setdefault(f[6], int(f[1]))

row = re.compile(r"^\s*([0-9a-f]{4}):([0-9a-f]{8})\s+(\S+)\s+([0-9a-f]{8})\s+(f\s+)?(?:i\s+)?(\S+)")
syms = []
for line in open(os.path.join(ROOT, "build/link/pass2.map"), encoding="latin-1"):
    m = row.match(line)
    if m:
        syms.append((int(m.group(4), 16), m.group(3), m.group(6), bool(m.group(5))))
syms.sort()
DATA_LO, DATA_HI = 0x82720000, 0x82720000 + int(11.7 * 2**20)
rows = []
for (va, name, obj, func), nxt in zip(syms, syms[1:]):
    if DATA_LO <= va < DATA_HI and not func:
        size = nxt[0] - va
        rows.append((size, name, obj))
rows.sort(reverse=True)
total_extra = 0
for size, name, obj in rows[:count]:
    r = retail.get(name)
    if r is None and name.startswith("?"):
        r = retail.get(name[1:].split("@")[0])
    print("%9d %9s  %-70s %s" % (size, r if r is not None else "-", name[:70], obj))
