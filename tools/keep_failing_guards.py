"""For units that fail to compile in the portable configuration, find the portable guard around each failing line
and print the console-branches.txt entry that would keep that block on the console branch.

  keep_failing_guards.py <compile log> [--apply "<comment>"]

Only for blocks whose portable side needs C++ the XDK compiler lacks AND whose console side is layout-independent
(e.g. static tables that the console takes from the retail image as data, which the link fills): read each one.
"""
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ERR = re.compile(r"^  (tu/\S+?): .*?override/(tu/\S+?)\((\d+)\): (C\d+)")
SWITCHED = re.compile(r"^#(if|elif) 1 // x360 portable \(was: (.*)\)$")

entries = []
for line in open(sys.argv[1], encoding="latin-1"):
    m = ERR.match(line)
    if not m:
        continue
    unit, path, n = m.group(1), m.group(2), int(m.group(3))
    lines = open(os.path.join(ROOT, "build", "override", path), encoding="latin-1").read().split("\n")
    depth = 0
    for i in range(n - 1, -1, -1):
        s = lines[i].strip()
        if re.match(r"#\s*endif", s):
            depth += 1
        elif re.match(r"#\s*if", s):
            if depth == 0:
                if SWITCHED.match(s):
                    j = i + 1
                    while not lines[j].strip():
                        j += 1
                    entries.append("%s|%s" % (path, lines[j].strip()))
                else:
                    print("# %s:%d: enclosing guard is not a switched portable guard: %s" % (path, n, s))
                break
            depth -= 1
for e in entries:
    print(e)
if len(sys.argv) > 3 and sys.argv[2] == "--apply" and entries:
    with open(os.path.join(ROOT, "console-branches.txt"), "a", encoding="utf-8", newline="\n") as f:
        f.write("\n# %s\n" % sys.argv[3] + "\n".join(entries) + "\n")
