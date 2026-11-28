"""After a compile, turn off the switched-on guards whose contents the console compiler rejects.

  reject_guards.py

For every unit that failed to compile from build/override, finds the switched-on guard that holds the first error
and marks its entry in enabled-guards.txt with `!` and the error, so the next build leaves that guard alone (the
link then generates the symbol from the retail image or as a stub, as before). Prints what it rejected.
"""
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from guards import scan

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BUILD = os.environ.get("X360_BUILD", os.path.join(ROOT, "build"))
REPO = os.environ.get("HALO3_REPO", os.path.join(ROOT, "upstream"))
LIST = os.path.join(ROOT, "enabled-guards.txt")

lines = [l.rstrip("\n") for l in open(LIST, encoding="utf-8")]
rejected = 0
for result in open(os.path.join(BUILD, "results.txt"), encoding="latin-1"):
    if not result.startswith("FAIL "):
        continue
    unit = result.split()[1]
    override = os.path.join(BUILD, "override", unit)
    log = os.path.join(BUILD, "log", unit[len("tu/"):].replace("/", "__")[:-len(".cpp")] + ".log")
    if not os.path.isfile(override) or not os.path.isfile(log):
        continue
    error = None
    for l in open(log, encoding="latin-1"):
        m = re.search(r"override[/\\]" + re.escape(unit).replace("/", r"[/\\]") + r"\((\d+)\)\s*:\s*(?:fatal )?error (C\d+: .*)", l.replace("\\\\", "\\"))
        if m:
            error = (int(m.group(1)) - 1, m.group(2).strip())
            break
    if error is None:
        continue
    text = open(override, encoding="latin-1", newline="").read().replace("\r\n", "\n").split("\n")
    at = error[0]
    depth = 0
    guard = None
    while at >= 0:   # the switched-on #if that encloses the error line
        s = text[at].strip()
        if re.match(r"#\s*endif", s) and at != error[0]:
            depth += 1
        elif re.match(r"#\s*if", s):
            if depth == 0:
                if s.startswith("#if 1 // x360"):
                    guard = at
                    break
            else:
                depth -= 1
        at -= 1
    if guard is None:
        print("%s: the first error is not inside a switched-on guard: %s" % (unit, error[1][:100]))
        continue
    upstream = open(os.path.join(REPO, unit), encoding="latin-1", newline="").read().replace("\r\n", "\n")
    inside = {ident for ident, _, g in scan(upstream) if g == guard}
    for i, l in enumerate(lines):
        if l.startswith(unit + "|") and l.split("|", 1)[1] in inside:
            lines[i] = "!%s  %s" % (l, error[1][:120])
            rejected += 1
            print("rejected %s: %s" % (l, error[1][:100]))
with open(LIST, "w", encoding="utf-8", newline="\n") as f:
    f.write("\n".join(lines) + "\n")
print("%d guards rejected" % rejected)
