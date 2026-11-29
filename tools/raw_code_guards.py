"""List console-only branches of upstream units that hold retail code addresses as plain numbers.

Upstream's byte-matching console build writes some function tables as the retail addresses of the functions
(`#if defined(_XBOX) && !defined(__clang__)` ... `{ 0x821f8e30, ... }` ... `#else` ... the real functions). In a
relinked build those numbers point into unrelated code: found in Xenia, the first looping sound of the main menu
called into the middle of facial_animation_channel_compute_phoneme_weights and never returned. Such a branch has to be
switched off (retail-layout-guards.txt) so the other branch, with the real functions, is compiled.

  raw_code_guards.py [upstream dir]      prints  unit|<first line of the guarded text>   for each such branch
                                          whose first branch holds a code address and that has an #else;
                                          branches without an #else are reported as comments (they need a hand edit).
"""
import glob
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CONSOLE = re.compile(r"#\s*if\s+defined\s*\(\s*_XBOX\s*\)\s*&&\s*!\s*defined\s*\(\s*__clang__\s*\)\s*$")
CODE = re.compile(r"\b0x82[0-7][0-9a-fA-F]{5}\b")   # inside the retail .text (0x82080000..0x8270e554)


def code_address(word):
    v = int(word, 16)
    return 0x82080000 <= v < 0x8271f000


def scan(path):
    lines = open(path, encoding="latin-1").read().split("\n")
    out = []
    i = 0
    while i < len(lines):
        if CONSOLE.match(lines[i].strip()):
            depth, j, else_at = 1, i + 1, None
            while j < len(lines) and depth:
                s = lines[j].strip()
                if re.match(r"#\s*if", s):
                    depth += 1
                elif re.match(r"#\s*endif", s):
                    depth -= 1
                elif depth == 1 and re.match(r"#\s*(else|elif)", s) and else_at is None:
                    else_at = j
                j += 1
            first_branch = lines[i + 1:else_at if else_at is not None else j - 1]
            hits = [w for l in first_branch if not l.strip().startswith("//") for w in CODE.findall(l) if code_address(w)]
            if hits:
                first_text = next((l.strip() for l in first_branch if l.strip()), "")
                out.append((i + 1, first_text, else_at is not None, len(hits)))
            i = j
            continue
        i += 1
    return out


def main():
    repo = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, "upstream")
    for path in sorted(glob.glob(os.path.join(repo, "tu", "**", "*.cpp"), recursive=True)):
        unit = os.path.relpath(path, repo).replace("\\", "/")
        for line, first, has_else, n in scan(path):
            if has_else:
                print("%s|%s" % (unit, first))
            else:
                print("# no #else (%d code addresses), %s line %d: %s" % (n, unit, line, first))


if __name__ == "__main__":
    main()
