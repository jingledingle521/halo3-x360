"""Check that the retail data copy landed on the retail addresses, and correct the padding if it did not.

  pads.py <link map> <anchors.txt> <pads.txt>

exit 0: both anchors are where the retail image has them.
exit 2: pads.txt was rewritten; run gen.py and the link again.
exit 1: it cannot fit (this image's code or tables in front of the copy are larger than the room the retail layout
        leaves).

rdata: bytes in front of the copy inside fill.obj's .rdata contribution (the copy follows this image's import table).
data:  the same inside .data (the copy follows this image's C run-time start-up tables).
text:  filler in .text, in 64 KiB steps, so that the .data section itself starts where the retail one does.
"""
import re
import sys

map_path, anchors_path, pads_path = sys.argv[1:4]
addr = {}
for line in open(map_path, encoding="latin-1"):
    m = re.match(r"\s[0-9a-f]{4}:[0-9a-f]{8}\s+(\S+)\s+([0-9a-f]{8})\s", line)
    if m:
        addr.setdefault(m.group(1), int(m.group(2), 16))
want = {}
for line in open(anchors_path):
    f = line.split()
    if len(f) == 2:
        want[f[0]] = int(f[1], 16)
pads = {"rdata": 0, "data": 0, "text": 0}
try:
    for line in open(pads_path):
        f = line.split()
        if len(f) == 2 and f[0] in pads:
            pads[f[0]] = int(f[1], 0)
except FileNotFoundError:
    pass

dr = want["x360_retail_rdata"] - addr["x360_retail_rdata"]
dd = want["x360_retail_data"] - addr["x360_retail_data"]
if dr == 0 and dd == 0:
    print("   retail data copy at its retail addresses (.rdata 0x%08x, .data 0x%08x)" % (want["x360_retail_rdata"], want["x360_retail_data"]))
    sys.exit(0)
new = dict(pads)
new["rdata"] = pads["rdata"] + dr
total = pads["data"] + dd
new["data"] = total % 0x10000
new["text"] = pads["text"] + (total - new["data"])
if new["rdata"] < 0:
    print("pads: this image's import table ends 0x%x bytes past where the retail .rdata copy must start" % -new["rdata"])
    sys.exit(1)
if new["text"] < 0:
    print("pads: this image's code and read-only data end 0x%x bytes past where the retail .data must start" % -new["text"])
    sys.exit(1)
with open(pads_path, "w", newline="\n") as f:
    for k in ("rdata", "data", "text"):
        f.write("%s 0x%x\n" % (k, new[k]))
print("   retail data copy off by .rdata %+d, .data %+d: padding now rdata 0x%x, data 0x%x, text 0x%x" % (dr, dd, new["rdata"], new["data"], new["text"]))
sys.exit(2)
