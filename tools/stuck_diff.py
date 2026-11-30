"""Show what changed in a stuck unit: read the "x360: dump" blocks src/x360_host.cpp writes with each STUCK (from
tools/loadwatch.py's output or a Xenia log) and print, per block, each 32-bit word that differs between the last good
moment and the stuck one, with its offset and both values as hex and as float.

  stuck_diff.py <log> [--all]     --all: every word of the stuck dump, not only the changed ones
"""
import re
import struct
import sys


def as_float(word):
    f = struct.unpack(">f", struct.pack(">I", word))[0]
    return "%-12.5g" % f if abs(f) < 1e9 and (f == 0 or abs(f) > 1e-9) else "-"


def main():
    path = sys.argv[1]
    show_all = "--all" in sys.argv
    dump = None
    for line in open(path, encoding="latin-1"):
        m = re.search(r"x360: dump begin (.*)", line)
        if m:
            dump = {"title": m.group(1).strip(), "good": {}, "now": {}}
            continue
        if dump is None:
            continue
        if "x360: dump end" in line:
            print("== " + dump["title"])
            for key in sorted(dump["now"]):
                block, at = key
                now = dump["now"][key]
                good = dump["good"].get(key, now if dump["same"].get(key) else None)
                for i in range(4):
                    g = good[i] if good else None
                    if show_all or (g is not None and g != now[i]):
                        print("  %-6s +%04x  good %s  now %08x   %s -> %s" % (
                            block, at + 4 * i, "%08x" % g if g is not None else "--------", now[i],
                            as_float(g) if g is not None else "", as_float(now[i])))
            dump = None
            continue
        m = re.search(r"x360: dump (\w+) ([0-9a-f]{4}) (good|now |same) ([0-9a-f]{8}) ([0-9a-f]{8}) ([0-9a-f]{8}) ([0-9a-f]{8})", line)
        if m:
            block, at, kind = m.group(1), int(m.group(2), 16), m.group(3).strip()
            words = [int(m.group(i), 16) for i in range(4, 8)]
            dump.setdefault("same", {})
            if kind == "good":
                dump["good"][(block, at)] = words
            else:
                dump["now"][(block, at)] = words
                if kind == "same":
                    dump["same"][(block, at)] = True


if __name__ == "__main__":
    main()
