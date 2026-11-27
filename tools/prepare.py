"""Derive the files the Xbox 360 build needs from upstream, into build/.

  prepare.py

  build/override/<unit>     upstream units with the edits of unit-edits.json applied
  build/shim-upstream/<h>   the upstream headers listed in upstream-headers.txt

Nothing under upstream/ is modified. An edit whose text is no longer found the expected number of times stops the
build: that is the signal that an upstream change touched something the 360 build depends on.
"""
import json
import os
import shutil
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BUILD = os.environ.get("X360_BUILD", os.path.join(ROOT, "build"))
REPO = os.environ.get("HALO3_REPO", os.path.join(ROOT, "upstream"))

problems = []

override = os.path.join(BUILD, "override")
shutil.rmtree(override, ignore_errors=True)
for entry in json.load(open(os.path.join(ROOT, "unit-edits.json"), encoding="utf-8")):
    path = os.path.join(REPO, entry["unit"])
    if not os.path.isfile(path):
        problems.append("%s: no longer in upstream" % entry["unit"])
        continue
    with open(path, "r", encoding="latin-1", newline="") as f:
        text = f.read()
    eol = "\r\n" if "\r\n" in text else "\n"
    for edit in entry["edits"]:
        found = text.count(edit["find"])
        if found != edit["count"]:
            problems.append("%s: %r found %d times, expected %d" % (entry["unit"], edit["find"], found, edit["count"]))
            continue
        text = text.replace(edit["find"], edit["replace"].replace("\n", eol))
    out = os.path.join(override, entry["unit"])
    os.makedirs(os.path.dirname(out), exist_ok=True)
    with open(out, "w", encoding="latin-1", newline="") as f:
        f.write(text)

shim = os.path.join(BUILD, "shim-upstream")
os.makedirs(shim, exist_ok=True)
copied = 0
for line in open(os.path.join(ROOT, "upstream-headers.txt"), encoding="utf-8"):
    rel = line.strip()
    if not rel or rel.startswith("#"):
        continue
    src = os.path.join(REPO, rel)
    if not os.path.isfile(src):
        problems.append("%s: no longer in upstream" % rel)
        continue
    dst = os.path.join(shim, os.path.basename(rel))
    if not os.path.isfile(dst) or open(src, "rb").read() != open(dst, "rb").read():
        shutil.copyfile(src, dst)
    copied += 1

for name in ("unit-flags.txt", "skip-units.txt"):
    for line in open(os.path.join(ROOT, name), encoding="utf-8"):
        unit = line.split("|")[0].strip()
        if unit and not unit.startswith("#") and not os.path.isfile(os.path.join(REPO, unit)):
            problems.append("%s names %s, which is no longer in upstream" % (name, unit))

if problems:
    print("prepare: the 360 overlay no longer fits upstream:")
    for p in problems:
        print("  " + p)
    sys.exit(1)
print("prepare: %d edited units, %d upstream headers" % (len(os.listdir(override)) and sum(len(f) for _, _, f in os.walk(override)), copied))
