"""List the clang guards of upstream's units and headers whose branches mention byte order or the host.

In the portable configuration (docs/PORTABLE.md) every `defined(_XBOX) && !defined(__clang__)` branch is switched off
and every `!defined(_XBOX) || defined(__clang__)` branch on, because the portable branch is what the PC port runs.
A few of those guards mean "big-endian host" rather than "byte-matching build" (the PC is little-endian): their
console branch must stay. This lists the candidates for console-branches.txt, to be read one by one.

  portable_audit.py [upstream dir]   ->   path:line: <guard>   [words found]
"""
import glob
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
WORDS = re.compile(r"endian|byte.?swap|bswap|_byteswap|little|host|__BYTE_ORDER|swap_", re.I)
GUARD = re.compile(r"#\s*(if|elif)\b.*__clang__")


def blocks(lines):
    """[(line index, guard line, text of the whole #if ... #endif)] for each clang guard."""
    out = []
    for i, l in enumerate(lines):
        if not GUARD.match(l.strip()):
            continue
        depth, j = 1, i + 1
        while j < len(lines) and depth:
            s = lines[j].strip()
            if re.match(r"#\s*if", s):
                depth += 1
            elif re.match(r"#\s*endif", s):
                depth -= 1
            j += 1
        out.append((i, l.strip(), "\n".join(lines[max(0, i - 4):j])))   # with the comment above the guard
    return out


FIELD = re.compile(r"^\s*(?:unsigned\s+|signed\s+)?(?:char|short|long|int|__int64|float|bool|[A-Za-z_]\w*)\s+(\w+)\s*(?::\s*\d+)?\s*;", re.M)


def reordered(text):
    """Both branches of an #if/#else declare the same fields, in another order (a bit-field or halfword layout for
    little-endian hosts)."""
    parts = re.split(r"^\s*#\s*else.*$", text, maxsplit=1, flags=re.M)
    if len(parts) != 2:
        return False
    a, b = FIELD.findall(parts[0]), FIELD.findall(parts[1])
    return len(a) >= 2 and sorted(a) == sorted(b) and a != b


def main():
    repo = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, "upstream")
    paths = glob.glob(os.path.join(repo, "tu", "**", "*.cpp"), recursive=True) + \
        glob.glob(os.path.join(repo, "include", "**", "*.h"), recursive=True)
    for path in sorted(paths):
        lines = open(path, encoding="latin-1").read().split("\n")
        rel = os.path.relpath(path, repo).replace("\\", "/")
        for i, guard, text in blocks(lines):
            words = sorted({w.lower() for w in WORDS.findall(text)})
            if reordered(text):
                words.append("same-fields-reordered")
            if words:
                print("%s:%d: %s   [%s]" % (rel, i + 1, guard, " ".join(words)))


if __name__ == "__main__":
    main()
