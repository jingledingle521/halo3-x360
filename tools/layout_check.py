"""For every data section of every compiled object: does it sit in the retail image as one block?

  layout_check.py [--list]

Upstream's units are written to compile to the retail objects, and the retail linker kept each object's part of a
section together. So for a section of an object, every symbol with a known retail address should give the same base
(address - offset in the section). This reports how many sections agree with themselves, and for which they do not.
"""
import glob, os, re, struct, sys, collections
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from objtrim import Obj, CODE, BSS, COMDAT

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BUILD = os.environ.get("X360_BUILD", os.path.join(ROOT, "build"))
REPO = os.environ.get("HALO3_REPO", os.path.join(ROOT, "upstream"))
BASE = 0x82000000


def load_names():
    by_unit = {}     # object stem -> {name: rva} from the unit's own annotations
    everywhere = {}  # name -> set of rvas
    for root in (os.path.join(REPO, "tu"), os.path.join(BUILD, "override", "tu")):
        for path in glob.glob(os.path.join(root, "**", "*.cpp"), recursive=True):
            rel = os.path.relpath(path, root).replace("\\", "/")
            stem = rel[:-4].replace("/", "__")
            for line in open(path, encoding="latin-1"):
                if line.startswith("// @address "):
                    parts = line.split()
                    if len(parts) >= 4:
                        by_unit.setdefault(stem, {})[parts[3]] = int(parts[2], 16)
                        everywhere.setdefault(parts[3], set()).add(int(parts[2], 16))
    for line in list(open(os.path.join(REPO, "metadata/matching/data-owners.tsv"), encoding="latin-1"))[1:]:
        f = line.rstrip("\n").split("\t")
        if len(f) >= 6 and f[5] == "0" and f[4]:
            everywhere.setdefault(f[4], set()).add(int(f[0], 16) - BASE)
    return by_unit, everywhere


def sections_of(path, by_unit, everywhere):
    """[(section index, name, flags, size, {offset: [symbols]}, {base: [symbol names]}, [unknown symbols])]"""
    o = Obj(open(path, "rb").read())
    if not o.ok:
        return []
    stem = os.path.basename(path)[:-4]
    own = by_unit.get(stem, {})
    out = []
    for k, s in enumerate(o.sections, 1):
        if s["flags"] & (CODE | COMDAT) or s["name"] in (b".drectve", b".pdata", b".xdata") or s["name"].startswith((b".debug", b".CRT", b".tls", b"/")):
            continue
        if s["size"] == 0:
            continue
        bases = collections.defaultdict(list)
        unknown = []
        members = [x for x in o.syms if x[3] == k and not o.is_section_symbol(x)]
        for x in members:
            name = x[1]
            if name in own:
                rvas = {own[name]}
            elif x[4] == 2 and name in everywhere:
                rvas = everywhere[name]
            else:
                unknown.append(name)
                continue
            for rva in rvas:
                if rva >= 0x400:
                    bases[rva - x[2]].append(name)
        out.append((k, s["name"].decode(), s["flags"], s["size"], members, dict(bases), unknown))
    return out


def main():
    by_unit, everywhere = load_names()
    stats = collections.Counter()
    size = collections.Counter()
    rows = []
    for path in sorted(glob.glob(os.path.join(BUILD, "obj", "*.obj"))):
        for k, name, flags, sz, members, bases, unknown in sections_of(path, by_unit, everywhere):
            kind = "bss" if flags & BSS else name
            if not bases:
                verdict = "no known address"
            else:
                best = max(bases.values(), key=len)
                named = sum(len(v) for v in bases.values())
                verdict = "one block" if len(best) == named else ("mostly one block" if len(best) * 10 >= named * 8 else "several blocks")
            stats[(kind, verdict)] += 1
            size[(kind, verdict)] += sz
            rows.append((os.path.basename(path), kind, verdict, sz, len(members), len(unknown), len(bases)))
    for key in sorted(stats):
        print("%-8s %-18s %5d sections %9d bytes" % (key[0], key[1], stats[key], size[key]))
    if "--list" in sys.argv:
        for r in rows:
            if r[2] not in ("one block",):
                print("  %-60s %-7s %-18s %8d bytes, %d symbols, %d without address, %d bases" % r)


if __name__ == "__main__":
    main()
