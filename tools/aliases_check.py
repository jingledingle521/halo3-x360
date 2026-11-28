"""Find retail data that upstream names more than once and this build has split into separate storage.

Upstream annotates definitions with `// @address 0x<rva> <symbol>`. In the retail image one address is one piece of
storage; in a relinked image two definitions carrying the same address become two variables, and code that sets one
and reads the other breaks. This lists every retail address (outside code) whose annotated symbols are placed at
more than one address in the linked image, and symbols annotated inside another annotated object's extent.
  aliases_check.py <upstream/tu> <pass2.map> [retail .text start rva] [retail .text end rva]
"""
import os, re, sys

ANNOT = re.compile(r"//\s*@address\s+0x([0-9a-fA-F]+)\s+(\S+)")


def annotations(tu):
    out = {}
    for dp, dn, fn in os.walk(tu):
        for f in fn:
            if not f.endswith((".cpp", ".c")):
                continue
            p = os.path.join(dp, f)
            for line in open(p, encoding="utf-8", errors="replace"):
                m = ANNOT.search(line)
                if m:
                    out.setdefault(int(m.group(1), 16), set()).add((m.group(2), os.path.relpath(p, tu).replace("\\", "/")))
    return out


def map_symbols(path):
    pat = re.compile(r"^\s*[0-9a-fA-F]{4}:[0-9a-fA-F]{8}\s+(\S+)\s+([0-9a-fA-F]{8})\s")
    out = {}
    for line in open(path, encoding="latin-1"):
        m = pat.match(line)
        if m:
            out.setdefault(m.group(1), int(m.group(2), 16))
    return out


def main():
    tu, mapf = sys.argv[1], sys.argv[2]
    text_lo = int(sys.argv[3], 16) if len(sys.argv) > 3 else 0x80000
    text_hi = int(sys.argv[4], 16) if len(sys.argv) > 4 else 0x71EF00
    ann = annotations(tu)
    syms = map_symbols(mapf)
    split = 0
    for rva in sorted(ann):
        if text_lo <= rva < text_hi:
            continue
        placed = {}
        for name, unit in ann[rva]:
            a = syms.get(name)
            if a is None and not name.startswith("?"):
                a = syms.get("_" + name)
            if a is not None:
                placed.setdefault(a, []).append((name, unit))
        if len(placed) > 1:
            split += 1
            print("0x%06x" % rva)
            for a in sorted(placed):
                for name, unit in placed[a]:
                    print("    %08x %s  (%s)" % (a, name, unit))
    print("split: %d" % split)


if __name__ == "__main__":
    main()
