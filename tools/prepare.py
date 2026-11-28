"""Derive the files the Xbox 360 build needs from upstream, into build/.

  prepare.py

  build/override/<unit>     upstream units with the guards of enabled-guards.txt switched on and the edits of
                            unit-edits.json applied
  build/shim-upstream/<h>   the upstream headers listed in upstream-headers.txt

Nothing under upstream/ is modified. An edit whose text is no longer found the expected number of times, or a guard
whose identifier is no longer defined inside a PC-only guard, stops the build: that is the signal that an upstream
change touched something the 360 build depends on.
"""
import json
import os
import re
import shutil
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from guards import scan

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BUILD = os.environ.get("X360_BUILD", os.path.join(ROOT, "build"))
REPO = os.environ.get("HALO3_REPO", os.path.join(ROOT, "upstream"))

problems = []
texts = {}   # unit -> text with \n line ends
eols = {}


def load(unit):
    if unit not in texts:
        path = os.path.join(REPO, unit)
        if not os.path.isfile(path):
            problems.append("%s: no longer in upstream" % unit)
            return None
        with open(path, "r", encoding="latin-1", newline="") as f:
            raw = f.read()
        eols[unit] = "\r\n" if "\r\n" in raw else "\n"
        texts[unit] = raw.replace("\r\n", "\n")
    return texts[unit]


guards_path = os.path.join(ROOT, "enabled-guards.txt")
enabled = 0
if os.path.isfile(guards_path):
    wanted = {}
    for line in open(guards_path, encoding="utf-8"):
        line = line.strip()
        if line and line[0] not in "#!":
            unit, ident = line.split("|", 1)
            wanted.setdefault(unit, []).append(ident)
    for unit, idents in wanted.items():
        text = load(unit)
        if text is None:
            continue
        defs = scan(text)
        lines = text.split("\n")
        for ident in idents:
            at = sorted({g for i, _, g in defs if i == ident})
            if not at:
                problems.append("%s: %s is no longer defined inside a PC-only guard" % (unit, ident))
                continue
            for g in at:
                if not lines[g].startswith("#if 1 "):
                    lines[g] = "#if 1 // x360: a relinked console build compiles this (was: %s)" % lines[g].strip()
                    enabled += 1
        texts[unit] = "\n".join(lines)

for entry in json.load(open(os.path.join(ROOT, "unit-edits.json"), encoding="utf-8")):
    text = load(entry["unit"])
    if text is None:
        continue
    for edit in entry["edits"]:
        if "regex" in edit:
            found = len(re.findall(edit["regex"], text, re.M))
            if found != edit["count"]:
                problems.append("%s: /%s/ found %d times, expected %d" % (entry["unit"], edit["regex"], found, edit["count"]))
                continue
            text = re.sub(edit["regex"], edit["replace"], text, flags=re.M)
            continue
        found = text.count(edit["find"])
        if found != edit["count"]:
            problems.append("%s: %r found %d times, expected %d" % (entry["unit"], edit["find"], found, edit["count"]))
            continue
        text = text.replace(edit["find"], edit["replace"])
    texts[entry["unit"]] = text

override = os.path.join(BUILD, "override")
stale = set()
for base, _, files in os.walk(override):
    for name in files:
        stale.add(os.path.relpath(os.path.join(base, name), override).replace("\\", "/"))
for unit, text in texts.items():
    out = os.path.join(override, unit)
    os.makedirs(os.path.dirname(out), exist_ok=True)
    data = text.replace("\n", eols[unit])
    stale.discard(unit)
    # rewritten only when it changes, so unchanged units are not recompiled
    if not os.path.isfile(out) or open(out, "r", encoding="latin-1", newline="").read() != data:
        with open(out, "w", encoding="latin-1", newline="") as f:
            f.write(data)
for unit in stale:
    os.remove(os.path.join(override, unit))
    # the object was built from the override: make the unit compile again from upstream
    if not unit.startswith("tu/"):
        continue
    name = unit[len("tu/"):].replace("/", "__")[:-len(".cpp")]
    for ext in (".obj", ".obj.recipe"):
        p = os.path.join(BUILD, "obj", name + ext)
        if os.path.isfile(p):
            os.remove(p)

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
print("prepare: %d units changed (%d guards switched on), %d upstream headers" % (len(texts), enabled, copied))
