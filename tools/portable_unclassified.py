"""Audit hits (tools/portable_audit.py) that console-branches.txt does not keep: each must be read and either kept
or knowingly left to the portable branch (listed in portable-reviewed.txt).

  portable_unclassified.py
"""
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def entries(name):
    out = set()
    path = os.path.join(ROOT, name)
    if os.path.isfile(path):
        for line in open(path, encoding="utf-8"):
            line = line.rstrip("\n")
            if line and not line.startswith("#"):
                out.add(tuple(line.split("|", 1)))
    return out


keep = entries("console-branches.txt") | entries("portable-reviewed.txt")
audit = subprocess.run([sys.executable, os.path.join(ROOT, "tools", "portable_audit.py")], capture_output=True,
                       text=True).stdout.split("\n")
for hit in audit:
    if not hit:
        continue
    loc = hit.split(": ")[0]
    path, line = loc.rsplit(":", 1)
    if (path, "*") in keep:
        continue
    lines = open(os.path.join(ROOT, "upstream", path), encoding="latin-1").read().split("\n")
    j = int(line)
    while not lines[j].strip():
        j += 1
    if (path, lines[j].strip()) in keep:
        continue
    print(hit[:200])
