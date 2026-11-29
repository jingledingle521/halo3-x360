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


# ---- configuration (docs/PORTABLE.md) ------------------------------------------------------------------------------
# portable (default): every unit and header takes the branch the PC port compiles (the one written for any compiler
#   and any data layout), except console-branches.txt (branches for little-endian hosts); headers are written to
#   build/override/include, which compile-unit.sh searches before upstream's include/.
# retail: the byte-matching branches, with the guard lists below (enabled-guards.txt, retail-layout-guards.txt).
CONFIG = os.environ.get("X360_CONFIG", "portable")
if CONFIG not in ("portable", "retail"):
    sys.exit("prepare: X360_CONFIG must be portable or retail, not %r" % CONFIG)
CONSOLE_ONLY = re.compile(r"#\s*(if|elif)\s+defined\s*\(\s*(?:_XBOX|_MSC_VER)\s*\)\s*&&\s*!\s*defined\s*\(\s*__clang__\s*\)\s*(//.*)?$")
# The same choice is also spelled with _MSC_VER (the console compiler). Plain defined(__clang__) is left alone: it
# selects compiler syntax (built-ins), and its #else is the MSVC spelling of the same operation.
PORTABLE_ONLY = re.compile(r"#\s*(if|elif)\s+(!\s*defined\s*\(\s*(?:_XBOX|_MSC_VER)\s*\)\s*\|\|\s*defined\s*\(\s*__clang__\s*\)|"
                           r"defined\s*\(\s*__clang__\s*\)\s*\|\|\s*!\s*defined\s*\(\s*_XBOX\s*\))\s*(//.*)?$")
portable_switched = 0
portable_kept = 0
if CONFIG == "portable":
    keep = set()
    for line in open(os.path.join(ROOT, "console-branches.txt"), encoding="utf-8"):
        line = line.rstrip("\n")
        if line.strip() and not line.startswith("#"):
            path, first = line.split("|", 1)
            keep.add((path, first.strip()))
    seen_keep = set()
    for top, pattern in (("tu", ".cpp"), ("include", ".h")):
        for base, _, files in os.walk(os.path.join(REPO, top)):
            for name in files:
                if not name.endswith(pattern):
                    continue
                rel = os.path.relpath(os.path.join(base, name), REPO).replace("\\", "/")
                with open(os.path.join(REPO, rel), "r", encoding="latin-1", newline="") as f:
                    if "__clang__" not in f.read():
                        continue
                lines = load(rel).split("\n")
                changed = False
                for i, l in enumerate(lines):
                    m1 = CONSOLE_ONLY.match(l.strip())
                    m2 = None if m1 else PORTABLE_ONLY.match(l.strip())
                    if not (m1 or m2):
                        continue
                    j = i + 1
                    while j < len(lines) and not lines[j].strip():
                        j += 1
                    first = lines[j].strip() if j < len(lines) else ""
                    if (rel, first) in keep or (rel, "*") in keep:
                        seen_keep.add((rel, "*"))
                        seen_keep.add((rel, first))
                        portable_kept += 1
                        continue
                    word = (m1 or m2).group(1)
                    lines[i] = "#%s %d // x360 portable (was: %s)" % (word, 0 if m1 else 1, l.strip())
                    portable_switched += 1
                    changed = True
                if changed:
                    texts[rel] = "\n".join(lines)
                else:
                    del texts[rel]
    for path, first in sorted(keep - seen_keep):
        problems.append("%s: no clang guard starts with %r any more (console-branches.txt)" % (path, first))

guards_path = os.path.join(ROOT, "enabled-guards.txt")
enabled = 0
if CONFIG == "retail" and os.path.isfile(guards_path):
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

# retail-layout-guards.txt: console-only branches that depend on where the retail image keeps its data (a struct laid
# over several units' variables, a neighbour reached by offset). A relinked image has another layout, so those guards
# are switched off and the other branch (the one the PC port runs) is compiled.
#   unit|<first line of the guarded text>    that guard (every occurrence with that first line)
#   unit|*                                   every console guard of the unit ...
#   unit|!<first line>                       ... except this one
CONSOLE_GUARD = re.compile(r"#\s*if\s+defined\s*\(\s*_XBOX\s*\)\s*&&\s*!\s*defined\s*\(\s*__clang__\s*\)\s*$")
layout_path = os.path.join(ROOT, "retail-layout-guards.txt")
layout_off = 0
if CONFIG == "retail" and os.path.isfile(layout_path):
    rules = {}
    for line in open(layout_path, encoding="utf-8"):
        line = line.rstrip("\n")
        if line.strip() and not line.startswith("#"):
            unit, key = line.split("|", 1)
            rules.setdefault(unit, []).append(key.strip())
    for unit, keys in rules.items():
        text = load(unit)
        if text is None:
            continue
        lines = text.split("\n")
        everything = "*" in keys
        keep = {k[1:].strip() for k in keys if k.startswith("!")}
        want = {k for k in keys if k != "*" and not k.startswith("!")}
        seen = set()
        for i, l in enumerate(lines):
            if not CONSOLE_GUARD.match(l.strip()):
                continue
            j = i + 1
            while j < len(lines) and not lines[j].strip():
                j += 1
            first = lines[j].strip() if j < len(lines) else ""
            seen.add(first)
            if (everything and first not in keep) or first in want:
                lines[i] = "#if 0 // x360: depends on the retail data layout (was: %s)" % l.strip()
                layout_off += 1
        for k in sorted((want | keep) - seen):
            problems.append("%s: no console guard starts with %r any more (retail-layout-guards.txt)" % (unit, k))
        texts[unit] = "\n".join(lines)

for entry in json.load(open(os.path.join(ROOT, "unit-edits.json"), encoding="utf-8")):
    if CONFIG not in entry.get("configs", ("portable", "retail")):
        continue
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

# A variable a header declares extern and a unit then defines `static`: clang keeps the first (external) linkage, the
# XDK compiler the second, so the other units' references found no definition and got a separate zeroed copy (found
# in Xenia: network_bandwidth_globals; network start-up never finished). The portable configuration drops the static.
STATIC_AFTER_EXTERN = re.compile(r"^static\s+((?:const\s+)?[\w:<>, ]+?[\s\*&]+)(\w+)(\s*(?:\[[^\]]*\])*\s*(?:=|;))", re.M)
static_extern = 0
if CONFIG == "portable":
    extern_names = set()
    EXTERN_DECL = re.compile(r"^\s*extern\s+(?:\"C\"\s+)?[^;(){}]*?\b(\w+)\s*(?:\[[^\]]*\])*\s*;", re.M)
    for base, _, files in os.walk(os.path.join(REPO, "include")):
        for name in files:
            if name.endswith(".h"):
                rel = os.path.relpath(os.path.join(base, name), REPO).replace("\\", "/")
                text = texts.get(rel) or open(os.path.join(REPO, rel), encoding="latin-1").read()
                extern_names.update(EXTERN_DECL.findall(text))
    for base, _, files in os.walk(os.path.join(REPO, "tu")):
        for name in files:
            if not name.endswith(".cpp"):
                continue
            rel = os.path.relpath(os.path.join(base, name), REPO).replace("\\", "/")
            text = texts.get(rel)
            if text is None:
                raw = open(os.path.join(REPO, rel), encoding="latin-1").read()
                if not any(m.group(2) in extern_names for m in STATIC_AFTER_EXTERN.finditer(raw.replace("\r\n", "\n"))):
                    continue
                text = load(rel)

            def unstatic(m):
                global static_extern
                if m.group(2) in extern_names:
                    static_extern += 1
                    return "/* x360 portable: was static (declared extern in a header) */ " + m.group(1) + m.group(2) + m.group(3)
                return m.group(0)
            texts[rel] = STATIC_AFTER_EXTERN.sub(unstatic, text)

# Retail addresses written as numbers in a pointer cast, `(T *)0x8273d318`: in the retail image they point at that
# datum or function; in this image something else sits there. Each becomes a symbol, x360_retail_<address>, which
# tools/gen.py resolves by what the retail image has at that address (found in Xenia: object_type_definitions[]
# pointed into this image's own data, and the type list built from it looped).
RETAIL_LITERAL = re.compile(r"\(\s*((?:const\s+)?[A-Za-z_][\w:<>]*(?:\s+const)?\s*\*+)\s*\)\s*0x(8[23][0-9a-fA-F]{6})\b")
retail_literals = 0
if CONFIG == "portable":
    for base, _, files in os.walk(os.path.join(REPO, "tu")):
        for name in files:
            if not name.endswith(".cpp"):
                continue
            rel = os.path.relpath(os.path.join(base, name), REPO).replace("\\", "/")
            text = texts.get(rel)
            if text is None:
                raw = open(os.path.join(REPO, rel), encoding="latin-1").read()
                if not RETAIL_LITERAL.search(raw):
                    continue
                text = load(rel)
            used = []

            def symbol(m):
                global retail_literals
                address = m.group(2).lower()
                if address not in used:
                    used.append(address)
                retail_literals += 1
                return "((%s)&x360_retail_%s)" % (m.group(1), address)
            text = RETAIL_LITERAL.sub(symbol, text)
            if used:
                decl = "".join('extern "C" char x360_retail_%s[];\n' % a for a in used)
                text = "// x360 portable: retail addresses as symbols (tools/gen.py resolves them)\n" + decl + text
            texts[rel] = text

# The portable branches are written for clang; the XDK compiler (2012) has no constexpr and no defaulted functions.
# Constructors lose constexpr (they run at dynamic initialization instead of compile time: same values, before
# main) and `T() = default;` becomes an empty constructor. Anything else C++11 is a unit edit.
CXX03_CONSTEXPR_CTOR = re.compile(r"\bconstexpr\s+(?=(\w+)\s*\()")
CXX03_DEFAULT = re.compile(r"\b(\w+)\s*\(\s*\)\s*=\s*default\s*;")
cxx03 = 0
if CONFIG == "portable":
    for unit in list(texts):
        t = texts[unit]
        n0 = t
        t = CXX03_CONSTEXPR_CTOR.sub("", t)
        t = CXX03_DEFAULT.sub(lambda m: "%s() {}" % m.group(1), t)
        if t != n0:
            cxx03 += 1
            texts[unit] = t
    for unit in list(texts):
        if re.search(r"\bconstexpr\b", texts[unit]):
            problems.append("%s: constexpr that is not a constructor (portable configuration: needs a unit edit)" % unit)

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
if CONFIG == "portable":
    print("prepare: portable configuration: %d files, %d guards switched to the portable branch, %d console branches kept, "
          "%d statics made external, %d retail address literals made symbols, %d upstream headers" % (len(texts), portable_switched, portable_kept, static_extern, retail_literals, copied))
else:
    print("prepare: %d units changed (%d guards switched on), %d upstream headers" % (len(texts), enabled, copied))
