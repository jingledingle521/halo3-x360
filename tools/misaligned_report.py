"""Name the guest addresses of Xenia's "misaligned vmx" lines (patched Xenia: --log_misaligned_vmx=true).

  misaligned_report.py <xenia.log> retail|ours

retail: names from upstream's retail-names.tsv; ours: from this build's final link map (build/link/pass2.map).
Prints one line per site: kind, address, function (+offset), the highest count logged.
"""
import bisect
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
log, which = sys.argv[1], sys.argv[2]

names = []
if which == "retail":
    for line in list(open(os.path.join(ROOT, "upstream/metadata/judge-inputs/retail-names.tsv"), encoding="latin-1"))[1:]:
        f = line.rstrip("\n").split("\t")
        if len(f) >= 8 and f[6]:
            names.append((0x82000000 + int(f[0], 16), f[7] or f[6]))
else:
    row = re.compile(r"^\s*[0-9a-f]{4}:[0-9a-f]{8}\s+(\S+)\s+([0-9a-f]{8})\s+f\s")
    for line in open(os.path.join(ROOT, "build/link/pass2.map"), encoding="latin-1"):
        m = row.match(line)
        if m:
            names.append((int(m.group(2), 16), m.group(1)))
names.sort()
keys = [a for a, _ in names]

sites = {}
pat = re.compile(r"misaligned vmx (\w+) pc=([0-9A-F]+) ea=([0-9A-F]+) n=(\d+)")
for line in open(log, encoding="utf-8", errors="replace"):
    m = pat.search(line)
    if m:
        key = (m.group(1), int(m.group(2), 16))
        sites[key] = max(sites.get(key, (0, ""))[0], int(m.group(4))), m.group(3)
for (kind, pc), (n, ea) in sorted(sites.items(), key=lambda s: s[0][1]):
    i = bisect.bisect_right(keys, pc) - 1
    name = "%s+0x%x" % (names[i][1], pc - names[i][0]) if i >= 0 else "?"
    print("%-5s %08X n>=%-7d ea=%s  %s" % (kind, pc, n, ea, name))
