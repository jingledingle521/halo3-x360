"""List what the 360 link generates (stubs, copied or zeroed data) although upstream's source defines it, inside a
guard the console compiler does not take.

  guarded.py            print the list
  guarded.py --write    also add the entries to enabled-guards.txt (unit|identifier), which tools/prepare.py applies

Run it after a link (it reads build/link/gen/manifest.tsv). Entries already in enabled-guards.txt are kept.
"""
import glob
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from guards import identifier_of, scan

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BUILD = os.environ.get("X360_BUILD", os.path.join(ROOT, "build"))
REPO = os.environ.get("HALO3_REPO", os.path.join(ROOT, "upstream"))
LIST = os.path.join(ROOT, "enabled-guards.txt")

wanted = {}
for line in list(open(os.path.join(BUILD, "link", "gen", "manifest.tsv"), encoding="latin-1"))[1:]:
    f = line.rstrip("\n").split("\t")
    if f[0] in ("stub", "zero", "zero-unknown", "data") and not f[1].startswith("retail_"):
        ident = identifier_of(f[1])
        if ident:
            wanted.setdefault(ident, f[0])

found = {}   # (unit, guard line) -> identifiers
for path in sorted(glob.glob(os.path.join(REPO, "tu", "**", "*.cpp"), recursive=True)):
    rel = os.path.relpath(path, REPO).replace("\\", "/")
    text = open(path, encoding="latin-1", newline="").read().replace("\r\n", "\n")
    for ident, _, guard in scan(text):
        if ident in wanted:
            found.setdefault((rel, guard), set()).add(ident)

entries = []
for (rel, guard), idents in sorted(found.items()):
    print("%s:%d" % (rel, guard + 1))
    for i in sorted(idents):
        print("    %-12s %s" % (wanted[i], i))
    entries.append("%s|%s" % (rel, sorted(idents)[0]))
print("\n%d identifiers in %d guards" % (len({i for v in found.values() for i in v}), len(found)))

if "--write" in sys.argv:
    have = [l.rstrip("\n") for l in open(LIST, encoding="utf-8")] if os.path.isfile(LIST) else [
        "# Guards of upstream units that the Xbox 360 build switches on: unit|identifier.",
        "# The guard is the PC-only #if around the definition of that identifier. Each holds a definition upstream's",
        "# byte-matching console build takes from the retail image by address, and a relinked build has to compile.",
        "# Maintained by tools/guarded.py --write; a line starting with ! is a guard tried and rejected (with why).",
    ]
    known = {l.lstrip("!").split("  ")[0] for l in have}
    added = [e for e in entries if e not in known]
    with open(LIST, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(have + added) + "\n")
    print("enabled-guards.txt: %d added" % len(added))
