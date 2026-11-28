"""List console-only branches of upstream units that look like they depend on the retail data layout.

  layout_scan.py [<upstream/tu>] [--all]

For every `#if defined(_XBOX) && !defined(__clang__)` guard it prints the unit, the line, the first line of the guarded
text (the key retail-layout-guards.txt uses) and which signs it found: a struct laid over other variables (view), a
neighbour reached by offset or CONTAINING_RECORD, a comment about a shared base/anchor/pool. It is a reading aid: the
decision to switch a guard off is made by reading the two branches. --all lists the guards with no sign too.
"""
import os, re, sys

CONSOLE_GUARD = re.compile(r"#\s*if\s+defined\s*\(\s*_XBOX\s*\)\s*&&\s*!\s*defined\s*\(\s*__clang__\s*\)\s*$")
SIGNS = (
    ("view", re.compile(r"_view\b|\bview\b", re.I)),
    ("containing", re.compile(r"CONTAINING_RECORD")),
    ("offset", re.compile(r"\(\s*(?:char|unsigned char|byte)\s*\*\s*\)\s*&?\s*\w+\s*[-+]\s*(?:0x)?[0-9a-f]+|&\w+\s*\)\s*[-+]\s*\d|\[-\d+\]")),
    ("cast-global", re.compile(r"reinterpret_cast<[^>]*[*&]\s*>\s*\(\s*&?\s*[gk]_\w+")),
    ("comment", re.compile(r"anchor|shared_bss|base register|shared bss|pooled|laid over|adjacent|overlay|same cell|bss cell|absolute symbol", re.I)),
    ("address", re.compile(r"0x82[0-9a-fA-F]{6}")),
)
KEEP = re.compile(r"__asm|_byteswap|__lwbrx|__stwbrx|__fsel|__vmx|__declspec\(naked\)|XM[A-Z]|__emit", re.I)


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    root = args[0] if args else os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "upstream", "tu")
    show_all = "--all" in sys.argv
    total = flagged = 0
    for dp, dn, fn in sorted(os.walk(root)):
        for f in sorted(fn):
            if not f.endswith((".cpp", ".c")):
                continue
            p = os.path.join(dp, f)
            lines = open(p, encoding="latin-1").read().replace("\r\n", "\n").split("\n")
            for i, l in enumerate(lines):
                if not CONSOLE_GUARD.match(l.strip()):
                    continue
                total += 1
                depth, j, body = 0, i + 1, []
                while j < len(lines):
                    s = lines[j].strip()
                    if re.match(r"#\s*if", s):
                        depth += 1
                    elif re.match(r"#\s*endif", s):
                        if depth == 0:
                            break
                        depth -= 1
                    elif depth == 0 and re.match(r"#\s*(else|elif)", s):
                        break
                    body.append(lines[j])
                    j += 1
                # the comment just above the guard often explains it
                text = "\n".join(lines[max(0, i - 3):i] + body)
                first = next((b.strip() for b in body if b.strip()), "")
                signs = [name for name, rx in SIGNS if rx.search(text)]
                keep = bool(KEEP.search("\n".join(body)))
                if signs or show_all:
                    flagged += bool(signs)
                    print("%s|%s\t# line %d, %d lines%s%s" % (os.path.relpath(p, os.path.dirname(root)).replace("\\", "/"), first, i + 1,
                                                          len(body), "; " + ",".join(signs) if signs else "", "; console-specific code" if keep else ""))
    print("# %d console guards, %d with signs of a retail-layout dependency" % (total, flagged), file=sys.stderr)


if __name__ == "__main__":
    main()
