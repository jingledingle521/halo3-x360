"""Split the units into those compile-unit.sh would rebuild and those it would only report.

  stale_units.py <units.txt> <results.txt> <stale.txt>

compile-unit.sh decides per unit whether its object is up to date: the object exists, is newer than the source (the
build/override copy when there is one), and was built with the same flags (<obj>.recipe). Asking it for every unit
costs a bash and several grep/sed processes per unit, about ten minutes for 1100 units on Windows. This makes the same
decision for all units in one process: up-to-date and skipped units go straight to results.txt ("OK" / "SKIP"), the rest
to stale.txt for compile-unit.sh. FORCE in the environment makes every unit stale, as it does in compile-unit.sh.
"""
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BUILD = os.environ.get("X360_BUILD", os.path.join(ROOT, "build"))
REPO = os.environ.get("HALO3_REPO", os.path.join(ROOT, "upstream"))


def read_lines(path):
    try:
        with open(path, encoding="utf-8", errors="replace", newline="") as f:
            return f.read().split("\n")
    except OSError:
        return []


_mtimes = {}


def mtime(path):
    """A file's modification time, cached (units share most headers); a missing file counts as changed now."""
    t = _mtimes.get(path)
    if t is None:
        try:
            t = os.path.getmtime(path)
        except OSError:
            t = float("inf")
        _mtimes[path] = t
    return t


def shim_time():
    """The newest header in shim/ (x360_clang_compat.h is force-included into every unit)."""
    shim = os.path.join(ROOT, "shim")
    return max([mtime(os.path.join(shim, n)) for n in os.listdir(shim) if n.endswith(".h")] or [0.0])


def headers_time(obj):
    """The newest of the headers the unit read when it was last compiled (<obj>.deps, from cl /showIncludes, written
    by compile-unit.sh). An object without one is stale: which headers it read is unknown, and a header it read may
    have changed or gone (2026-11-29: phys_island.h's override was dropped and no unit rebuilt)."""
    try:
        with open(obj + ".deps", encoding="utf-8", errors="replace") as f:
            deps = [l.strip() for l in f if l.strip()]
    except OSError:
        return float("inf")
    newest = 0.0
    for path in deps:
        if not os.path.isabs(path):
            path = os.path.join(REPO, path)
        newest = max(newest, mtime(os.path.normcase(os.path.normpath(path))))
    return newest


def main():
    units_path, results_path, stale_path = sys.argv[1:4]
    units = [u.rstrip("\r") for u in read_lines(units_path) if u.strip()]
    skip = {l.rstrip("\r") for l in read_lines(os.path.join(ROOT, "skip-units.txt"))}
    unit_flags = read_lines(os.path.join(ROOT, "unit-flags.txt"))
    portable = os.environ.get("X360_CONFIG", "portable") == "portable"
    force = bool(os.environ.get("FORCE"))
    results, stale = [], []
    for unit in units:
        if unit in skip:
            results.append("SKIP " + unit)
            continue
        name = unit[3:] if unit.startswith("tu/") else unit
        name = name.replace("/", "__")
        if name.endswith(".cpp"):
            name = name[:-4]
        obj = os.path.join(BUILD, "obj", name + ".obj")
        src = os.path.join(BUILD, "override", unit)
        if not os.path.isfile(src):
            src = os.path.join(REPO, unit)
        if force or not os.path.isfile(obj):
            stale.append(unit)
            continue
        # The recipe as compile-unit.sh writes it: "<@flags of the source> <unit-flags.txt extra>".
        flags = ""
        for line in read_lines(src):
            if line.startswith("// @flags"):
                flags = line[len("// @flags "):]
                if flags.endswith("\r"):
                    flags = flags[:-1]
                break
        extra = ""
        for line in unit_flags:
            if unit + "|" in line:
                extra = line.split("|", 1)[1].replace("\r", "")
                break
        if portable:
            extra = extra + " /FIx360_clang_compat.h"
        recipe = flags + " " + extra
        try:
            with open(obj + ".recipe", encoding="utf-8", newline="") as f:
                built = f.read()
        except OSError:
            built = None
        obj_time = os.path.getmtime(obj)
        if obj_time > os.path.getmtime(src) and built == recipe and obj_time > headers_time(obj):
            results.append("OK " + unit)
        else:
            stale.append(unit)
    # Objects of units that upstream removed or renamed (the unit is the object's name with its first "__" a "/").
    obj_dir = os.path.join(BUILD, "obj")
    wanted = set(units)
    for entry in os.listdir(obj_dir) if os.path.isdir(obj_dir) else []:
        if entry.endswith(".obj") and "tu/" + entry[:-4].replace("__", "/", 1) + ".cpp" not in wanted:
            for path in (os.path.join(obj_dir, entry), os.path.join(obj_dir, entry + ".recipe"),
                         os.path.join(obj_dir, entry + ".deps")):
                if os.path.exists(path):
                    os.remove(path)
    with open(results_path, "w", encoding="utf-8", newline="\n") as f:
        f.write("".join(r + "\n" for r in results))
    with open(stale_path, "w", encoding="utf-8", newline="\n") as f:
        f.write("".join(u + "\n" for u in stale))
    print("units: %d up to date, %d to compile" % (len(results), len(stale)))


if __name__ == "__main__":
    main()
