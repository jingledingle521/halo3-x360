"""Define what the Xbox 360 link leaves undefined, from the owner's retail image.

  gen.py TRIAL.log TRIAL.map OUT_DIR

Reads the trial link's unresolved symbols and its map (what is defined), the repo's address metadata and fill specs,
and retail/default.pe. Writes OUT_DIR/fill.obj (data with retail contents, pointers as relocations; zeroed storage;
function stubs that name themselves and stop) and OUT_DIR/manifest.tsv (one row per generated symbol), plus
OUT_DIR/checks.tsv, which verify.py compares against the linked image.

Unlike the PC build's retailfill there is no byte swapping and no ABI adaptation: the console build has the retail
image's byte order, pointer size and calling convention.
"""
import glob
import os
import re
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import coff
from coffread import defined_externals, library_symbols, relocs_to, initialized_externals

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BUILD = os.environ.get("X360_BUILD", os.path.join(ROOT, "build"))
REPO = os.environ.get("HALO3_REPO", os.path.join(ROOT, "upstream"))
BASE = 0x82000000
RDATA = (0x400, 0x5DA00)
TEXT = ((0x80000, 0x70E600), (0x70E600, 0x720000))  # .text, BINK
DATA = (0x720000, 0x11DB600)
MAX_GAP = 0x10000

image = bytearray(open(os.path.join(ROOT, "retail", "default.pe"), "rb").read())


def be32(rva):
    return struct.unpack_from(">I", image, rva)[0]


def in_text(rva):
    return any(lo <= rva < hi for lo, hi in TEXT)


def in_image(word):
    return BASE <= word < BASE + len(image)


def is_function_name(name):
    """MS mangling: a function has a calling-convention code after its scope; data has a storage class digit."""
    if not name.startswith("?"):
        return None
    if name.startswith("??_7") or name.startswith("??_R") or name.startswith("??_C"):
        return False
    m = re.search(r"@@(.)", name)
    if not m:
        return None
    return not m.group(1).isdigit()


# ---- inputs ---------------------------------------------------------------------------------------------------
trial_log, trial_map, out_dir = sys.argv[1:4]
os.makedirs(out_dir, exist_ok=True)

undefined = []
for line in open(trial_log, encoding="latin-1"):
    m = re.search(r'unresolved external symbol (?:"[^"]*" \((\S+)\)|(\S+))', line)
    if m:
        name = m.group(1) or m.group(2)
        if name not in undefined:
            undefined.append(name)
undefined_set = set(undefined)

defined = set()
for line in open(trial_map, encoding="latin-1"):
    m = re.match(r"\s[0-9a-f]{4}:[0-9a-f]{8}\s+(\S+)\s+([0-9a-f]{8})\s", line)
    if m and m.group(2) != "00000000" and m.group(1) not in undefined_set:
        defined.add(m.group(1))

owned = set()    # every address the metadata attributes to something: bounds for sizes
# The map only lists what the trial link kept (/OPT:REF): add what the objects and the libraries can supply.
defined |= defined_externals(glob.glob(os.path.join(BUILD, "obj", "*.obj")) + glob.glob(os.path.join(BUILD, "xobj", "*.obj")) + glob.glob(os.path.join(BUILD, "link", "*.obj")))
defined -= undefined_set
library_names = set()
for lib in open(os.path.join(BUILD, "link", "all-libs.txt")).read().splitlines():
    if lib.strip():
        library_names |= library_symbols(lib.strip())
defined |= library_names - undefined_set

names = {}       # rva -> [names], in order of trust
spec_names = {}  # rva -> name (a spec's `name` line wins)


def add_name(rva, name):
    lst = names.setdefault(rva, [])
    if name not in lst:
        lst.append(name)


for root in (os.path.join(REPO, "tu"), os.path.join(BUILD, "override", "tu")):
    for path in glob.glob(os.path.join(root, "**", "*.cpp"), recursive=True):
        for line in open(path, encoding="latin-1"):
            if line.startswith("// @address "):
                parts = line.split()
                if len(parts) >= 4:
                    add_name(int(parts[2], 16), parts[3])
for line in list(open(os.path.join(REPO, "metadata/matching/data-owners.tsv"), encoding="latin-1"))[1:]:
    f = line.rstrip("\n").split("\t")
    if len(f) >= 6 and f[5] == "0" and f[4]:
        add_name(int(f[0], 16) - BASE, f[4])
    if len(f) >= 1 and f[0].startswith("0x"):
        owned.add(int(f[0], 16) - BASE)
retail_function_size = {}
for line in list(open(os.path.join(REPO, "metadata/judge-inputs/retail-names.tsv"), encoding="latin-1"))[1:]:
    f = line.rstrip("\n").split("\t")
    if len(f) >= 7 and f[6]:
        rva = int(f[0], 16)
        add_name(rva, f[6])
        retail_function_size[rva] = int(f[1])
        for alias in (f[10].split(",") if len(f) > 10 and f[10] else []):
            add_name(rva, alias.strip())


class Datum:
    def __init__(self, sym, rva, layout=None, size=None, origin="auto"):
        self.sym, self.rva, self.layout, self.origin = sym, rva, layout, origin
        self.size = size
        self.aliases = []


WIDTH = {"p": 4, "w": 4, "a": 4, "t": 4, "q": 8, "h": 2, "b": 1, "z": 1}
spec_datums = {}   # sym -> Datum
spec_by_rva = {}
pool = None
aliases = {}       # undefined name -> the name that defines it

for path in sorted(glob.glob(os.path.join(REPO, "port/probe/fill/*.spec"))):
    for line in open(path, encoding="latin-1"):
        f = line.split("#")[0].replace("!", "@").split()   # the specs spell `@` as `!` (ELF assembly)
        if not f:
            continue
        if f[0] == "name" and len(f) == 3:
            rva = int(f[1], 16)
            rva -= BASE if rva >= BASE else 0
            spec_names[rva] = f[2]
        elif f[0] == "pool" and len(f) == 4:
            lo, hi = (int(x, 16) for x in f[2:4])
            pool = (f[1], lo - (BASE if lo >= BASE else 0), hi - (BASE if hi >= BASE else 0))
        elif f[0] == "patch" and len(f) == 3:
            at = int(f[1], 16)
            at -= BASE if at >= BASE else 0
            for w in open(os.path.join(REPO, f[2])).read().split():
                struct.pack_into(">I", image, at, int(w, 16))
                at += 4
        elif f[0] == "datum" and len(f) >= 4:
            rva = int(f[2], 16)
            rva -= BASE if rva >= BASE else 0
            layout = []
            for tok in f[3:]:
                kind = tok[0]
                if kind not in WIDTH:
                    raise SystemExit("bad token %s in %s" % (tok, path))
                target = None
                count = 1
                if kind == "t":
                    if "=" in tok:
                        target = tok.split("=", 1)[1]
                elif len(tok) > 1:
                    count = int(tok[1:])
                layout.extend([(kind, target)] * count)
            d = Datum(f[1], rva, layout, sum(WIDTH[k] for k, _ in layout), "spec")
            spec_datums[d.sym] = d
            spec_by_rva.setdefault(rva, d)

alias_path = os.path.join(REPO, "port/probe/fill/aliases.ld")
for m in re.finditer(r'"([^"]+)"\s*=\s*"([^"]+)"\s*;', open(alias_path, encoding="latin-1").read()):
    aliases[m.group(1).replace("!", "@")] = m.group(2).replace("!", "@")

# This build's own alternate names (aliases.txt), for functions the installed XDK provides under another name.
for line in open(os.path.join(ROOT, "aliases.txt"), encoding="utf-8"):
    line = line.split("#")[0].strip()
    if "=" in line:
        aliases[line.split("=", 1)[0].strip()] = line.split("=", 1)[1].strip()

known = sorted(set(names) | set(spec_names) | {d.rva for d in spec_datums.values()} | owned)


def gap_size(rva):
    import bisect
    i = bisect.bisect_right(known, rva)
    nxt = known[i] if i < len(known) else rva + MAX_GAP
    return max(4, min(nxt - rva, MAX_GAP))


def retail_address(name):
    """The retail address of a symbol the link wants, or None."""
    if name in spec_datums:
        return spec_datums[name].rva
    for rva, n in spec_names.items():
        if n == name:
            return rva
    return name_to_rva.get(name)


name_to_rva = {}
for rva, lst in names.items():
    for n in lst:
        name_to_rva.setdefault(n, rva)

# ---- what to generate -----------------------------------------------------------------------------------------
scheduled = {}     # sym -> Datum (data with a retail address)
order = []
stubs = {}         # function name -> why
zero_unknown = []  # data names with no retail address
notes = []
dropped = []   # pointers this tool could not carry over


pool_members = []
pool_datum = None


def schedule(d):
    """Queue a datum. A words-only spec datum inside the pool range becomes a name inside the one pool datum, at its
    retail offset, as in the PC build: source reads the retail constant pool at fixed offsets from such names."""
    global pool_datum
    if d.sym in scheduled:
        return scheduled[d.sym]
    if pool and d.origin == "spec" and pool[1] <= d.rva < pool[2] and all(k == "w" for k, _ in d.layout):
        if pool_datum is None:
            n = (pool[2] - pool[1]) // 4
            pool_datum = Datum(pool[0], pool[1], [("w", None)] * n, 4 * n, "pool")
            scheduled[pool_datum.sym] = pool_datum
            order.append(pool_datum)
        scheduled[d.sym] = d
        pool_members.append(d)
        return d
    scheduled[d.sym] = d
    order.append(d)
    return d


def schedule_name(name, rva):
    if name in spec_datums:
        return schedule(spec_datums[name])
    if rva in spec_by_rva and spec_by_rva[rva].sym not in defined:
        d = schedule(spec_by_rva[rva])
        if name != d.sym and name not in d.aliases:
            d.aliases.append(name)
        return d
    for d in order:
        if d.rva == rva and d.origin == "auto" and d.sym != name:
            # a second generated name for the same retail address: one variable
            if name not in d.aliases:
                d.aliases.append(name)
            scheduled[name] = d
            return d
    return schedule(Datum(name, rva, None, gap_size(rva)))


def looks_like_string(rva):
    n = 0
    while rva + n < len(image) and image[rva + n] != 0:
        c = image[rva + n]
        if (c < 0x20 and c not in (9, 10, 13)) or c >= 0x7F:
            return 0
        n += 1
        if n > 4096:
            return 0
    return n


def containing(rva):
    """A scheduled datum that holds this address, if any."""
    for d in order:
        if d is not pool_datum and d.rva <= rva < d.rva + d.size:
            return d
    return None


def resolve(word, where):
    """A pointer word of the retail image -> (symbol, displacement) in this link, or None to keep the word."""
    if word == 0:
        return None
    if not in_image(word):
        return None
    rva = word - BASE
    d = containing(rva)
    if d is not None:
        return (d.sym, rva - d.rva)
    cands = ([spec_names[rva]] if rva in spec_names else []) + names.get(rva, [])
    for n in cands:
        if n in defined:
            return (n, 0)
    if in_text(rva):
        if cands:
            n = cands[0]
            stubs.setdefault(n, "pointed to by %s" % where)
            return (n, 0)
        n = "retail_fn_%06x" % rva
        stubs.setdefault(n, "unnamed retail function, pointed to by %s" % where)
        return (n, 0)
    if rva in spec_by_rva:
        return (schedule(spec_by_rva[rva]).sym, 0)
    for n in cands:
        if is_function_name(n) is not True:
            return (schedule_name(n, rva).sym, 0)
    length = looks_like_string(rva)
    if length and not cands:
        return (schedule(Datum("retail_str_%06x" % rva, rva, [("b", None)] * (length + 1), length + 1, "string")).sym, 0)
    # an address inside a named datum
    import bisect
    i = bisect.bisect_right(known, rva) - 1
    if i >= 0 and rva - known[i] < MAX_GAP and not in_text(known[i]):
        start = known[i]
        for n in ([spec_names[start]] if start in spec_names else []) + names.get(start, []):
            if n in defined:
                return (n, rva - start)
        if start in spec_by_rva or names.get(start):
            n = spec_by_rva[start].sym if start in spec_by_rva else names[start][0]
            d = schedule_name(n, start)
            if rva < d.rva + d.size:
                return (d.sym, rva - d.rva)
    if not (RDATA[0] <= rva < RDATA[1]):
        # not copied: a second copy of a game global would silently diverge from the one the source defines
        dropped.append("%s -> 0x%06x: unnamed writable data, pointer left null" % (where, rva))
        return ("", 0)
    d = schedule(Datum("retail_%06x" % rva, rva, None, gap_size(rva), "anonymous"))
    return (d.sym, 0)


obj_relocs = relocs_to(glob.glob(os.path.join(BUILD, "obj", "*.obj")) + glob.glob(os.path.join(BUILD, "xobj", "*.obj")), undefined_set)

# names another object can really link against (the map also lists file-local symbols)
linkable = defined_externals(glob.glob(os.path.join(BUILD, "obj", "*.obj")) + glob.glob(os.path.join(BUILD, "xobj", "*.obj"))) - undefined_set

# ---- the retail image's zero-initialised data, mirrored -----------------------------------------------------------
# Upstream's console code reads variables where the retail image keeps them: a struct laid over several units'
# globals, a neighbour reached by offset, one variable under two names. In the retail image all of that is the part
# of .data that has no file content. fill.obj reserves a block of the same size and defines every named variable at
# its retail offset in it; it is linked first, so these definitions are the ones kept and every reference - also from
# the unit that defines the variable itself - lands in the mirror, at the retail layout.
# Not covered: file-static variables (a static cannot be redefined from outside; see retail-layout-guards.txt) and
# variables a unit defines with initial content.
def retail_bss_range():
    e = struct.unpack_from("<I", image, 0x3C)[0]
    n = struct.unpack_from("<H", image, e + 6)[0]
    o = e + 24 + struct.unpack_from("<H", image, e + 20)[0]
    for k in range(n):
        if bytes(image[o:o + 8]).rstrip(b"\0") == b".data":
            vsize, va, rsize = struct.unpack_from("<III", image, o + 8)
            return va + rsize, va + vsize
        o += 40
    raise SystemExit("retail image has no .data section")


MIRROR_LO, MIRROR_HI = retail_bss_range()
MIRROR_BASE = MIRROR_LO & ~0x7F      # keeps every variable's alignment (up to 512, the image's section alignment) as in retail
initialized = initialized_externals(glob.glob(os.path.join(BUILD, "obj", "*.obj")) + glob.glob(os.path.join(BUILD, "xobj", "*.obj")))
mirror = {}        # name -> retail rva
mirror_skipped = []
for rva in sorted(set(names) | set(spec_names)):
    if not MIRROR_LO <= rva < MIRROR_HI:
        continue
    for n in ([spec_names[rva]] if rva in spec_names else []) + names.get(rva, []):
        if is_function_name(n) is True or n in mirror:
            continue
        if n in library_names:
            # the installed XDK's own variable: its size and meaning belong to this XDK's library, not to the retail one
            continue
        if n in initialized:
            mirror_skipped.append("%s: retail keeps it in zero-initialised data at 0x%06x, but a unit defines it with content; left to the unit" % (n, rva))
            continue
        mirror[n] = rva

cxx_data = {}
for sym in defined:
    if sym.startswith("?") and not sym.startswith("??") and "@@3" in sym:
        cxx_data.setdefault(sym[1:].split("@")[0], []).append(sym)
same_datum = {}
joined = []      # (size, [(name, offset)]) from joined-symbols.txt, for blocks the link wants
joined_names = set()
for line in open(os.path.join(ROOT, "joined-symbols.txt"), encoding="utf-8"):
    f = line.split("#")[0].split()
    if len(f) >= 2:
        members = [(m.split("@")[0], int(m.split("@")[1], 0)) for m in f[1:]]
        if any(n in undefined_set for n, _ in members):
            joined.append((int(f[0], 0), members))
            joined_names.update(n for n, _ in members)
tls = []
for name in undefined:
    if name in joined_names:
        continue
    if 0x0F in obj_relocs.get(name, ()):   # SECREL16: a __declspec(thread) variable
        tls.append(name)
        continue
    if name in aliases and (aliases[name] in defined or aliases[name] in undefined_set or retail_address(aliases[name]) is not None):
        continue
    rva = retail_address(name)
    if rva is None and name.startswith("?") and "@@3" in name:
        # a C++ global whose address the metadata records under its plain name
        rva = retail_address(name[1:].split("@")[0])
    if rva is None and not name.startswith("?") and len(cxx_data.get(name, ())) == 1:
        # a C name for a datum the source defines once as a C++ global: one object, two names (as upstream's stubgen)
        same_datum[name] = cxx_data[name][0]
        continue
    func = is_function_name(name)
    if func is None:
        if rva is not None:
            func = in_text(rva)
        else:
            func = coff.REL24 in obj_relocs.get(name, ())
    if not func and name in mirror:
        continue
    if not func and rva is not None and MIRROR_LO <= rva < MIRROR_HI and name not in initialized and name not in library_names:
        mirror[name] = rva
        continue
    if not func and rva is not None and name not in spec_datums:
        # One retail datum, two names: the source defines it under another name at the same retail address (a class
        # static and a C global, say). In the retail image they are one variable, so they must be one here too.
        # Only for storage that is zero in the retail image (variables). A name over initialised retail data is
        # usually a wider view of constants; that keeps its own copy of the retail bytes (reported in notes.txt).
        twin = next((n for n in names.get(rva, ()) if n != name and n in linkable and is_function_name(n) is not True), None)
        if twin is not None:
            if not any(image[rva:rva + gap_size(rva)]):
                same_datum[name] = twin
                continue
            notes.append("%s: same retail address as %s, kept as a separate copy of initialised retail data" % (name, twin))
    if func:
        stubs.setdefault(name, "undefined in source")
    elif rva is None:
        zero_unknown.append(name)
    else:
        schedule_name(name, rva)

for target in set(aliases.values()):
    if target not in defined and target not in scheduled and any(a in undefined_set for a, t in aliases.items() if t == target):
        rva = retail_address(target)
        if rva is not None:
            schedule_name(target, rva)
        elif target not in zero_unknown:
            zero_unknown.append(target)

# ---- emit -----------------------------------------------------------------------------------------------------
obj = coff.Coff()
data = bytearray()
data_relocs = []
bss_size = 0
bss_syms = []
manifest = []
checks = []   # (kind, symbol, offset, target symbol, displacement) or (bytes, symbol, offset, hex)


def place(buf_len, rva, align=16):
    pad = (-buf_len) % align
    pad += (rva - (buf_len + pad)) % align if rva is not None else 0
    return pad


i = 0
while i < len(order):   # resolve() may schedule more
    d = order[i]
    i += 1
    layout = d.layout or [("a", None)] * (d.size // 4) + [("b", None)] * (d.size % 4)
    raw = bytes(image[d.rva:d.rva + d.size]).ljust(d.size, b"\0")
    body = bytearray()
    rel = []
    off = 0
    for kind, target in layout:
        w = WIDTH[kind]
        chunk = raw[off:off + w]
        if kind == "z":
            chunk = b"\0"
        elif kind in ("p", "t", "a") and len(chunk) == 4:
            word = struct.unpack(">I", chunk)[0]
            r = (target, 0) if target else (resolve(word, "%s+0x%x" % (d.sym, off)) if (kind != "a" or in_image(word)) else None)
            if target and target not in defined and target not in scheduled:
                stubs.setdefault(target, "named by a fill spec slot of %s" % d.sym)
            if r is not None and r[0] == "":
                chunk = bytes(4)
            elif r is not None:
                chunk = struct.pack(">I", r[1] & 0xFFFFFFFF)
                rel.append((off, r[0], r[1]))
            elif kind in ("p", "t") and word != 0:
                notes.append("%s+0x%x: 0x%08x kept as a plain word (not an image address)" % (d.sym, off, word))
        body += chunk
        off += w
    d.body, d.rel = body, rel

for d in order:
    if not any(d.body) and not d.rel:
        pad = place(bss_size, d.rva)
        bss_size += pad
        bss_syms.append((d, bss_size))
        bss_size += d.size
        manifest.append(("zero", d.sym, "0x%06x" % d.rva, d.size, d.origin))
        continue
    data += bytes(place(len(data), d.rva))
    d.offset = len(data)
    for off, sym, disp in d.rel:
        data_relocs.append((d.offset + off, sym))
        checks.append(("ptr", d.sym, off, sym, disp))
    checks.append(("bytes", d.sym, 0, bytes(d.body).hex(), ",".join(str(off) for off, _, _ in d.rel)))
    data += d.body
    manifest.append(("data", d.sym, "0x%06x" % d.rva, d.size, "%s, %d pointers" % (d.origin, len(d.rel))))

sec_data = obj.section(".data", coff.DATA_FLAGS, bytes(data), align=16)
for d in order:
    if hasattr(d, "offset"):
        obj.define(d.sym, sec_data, d.offset)
        for a in d.aliases:
            obj.define(a, sec_data, d.offset)
for d in pool_members:
    at = pool_datum.offset + d.rva - pool_datum.rva
    obj.define(d.sym, sec_data, at)
    for a in d.aliases:
        obj.define(a, sec_data, at)
    manifest.append(("pool-name", d.sym, "0x%06x" % d.rva, d.size, "inside " + pool_datum.sym))
    checks.append(("at", d.sym, 0, pool_datum.sym, d.rva - pool_datum.rva))
for off, sym in data_relocs:
    sec_data.reloc(off, sym, coff.ADDR32)

for name in zero_unknown:
    pad = (-bss_size) % 16
    bss_size += pad
    bss_syms.append((Datum(name, None, None, 0x1000, "no retail address"), bss_size))
    bss_size += 0x1000
    manifest.append(("zero-unknown", name, "-", 0x1000, "no retail address known: 4 KiB of zeros"))
joined_at = []
for size, members in joined:
    bss_size += (-bss_size) % 16
    for n, off in members:
        if n not in defined:
            joined_at.append((n, bss_size + off))
            manifest.append(("joined", n, "-", size, "zeroed block shared with " + ", ".join(m for m, _ in members if m != n)))
    bss_size += size
sec_bss = obj.section(".bss", coff.BSS_FLAGS, b"", size=bss_size, align=16)
for n, off in joined_at:
    obj.define(n, sec_bss, off)
for d, off in bss_syms:
    obj.define(d.sym, sec_bss, off)
    for a in d.aliases:
        obj.define(a, sec_bss, off)

sec_mirror = obj.section(".bss$r", coff.BSS_FLAGS, b"", size=MIRROR_HI - MIRROR_BASE, align=128)
for n, rva in sorted(mirror.items(), key=lambda x: (x[1], x[0])):
    if n in scheduled or n in zero_unknown:
        continue
    obj.define(n, sec_mirror, rva - MIRROR_BASE)
    manifest.append(("mirror", n, "0x%06x" % rva, 0, "replaces a unit's own storage" if n in defined else "not defined by any unit"))
notes.extend(mirror_skipped)
with open(os.path.join(out_dir, "mirror-names.txt"), "w", encoding="latin-1", newline="\n") as f:
    f.write("".join(n + "\n" for n in sorted(mirror) if n not in scheduled and n not in zero_unknown))

# Function stubs: r3 = the function's name, then x360_stub_called (tools/x360_runtime.c), which reports it and stops.
strings = bytearray()
code = bytearray()
sec_text = obj.section(".text", coff.TEXT_FLAGS, b"", align=4)
sec_str = obj.section(".rdata", coff.RDATA_FLAGS, b"", align=4)
obj.define("x360_stub_names", sec_str, 0, external=False)
for name in sorted(stubs):
    if name in scheduled or name in defined:
        continue
    at = len(code)
    soff = len(strings)
    strings += name.encode("latin-1") + b"\0"
    code += struct.pack(">3I", 0x3C600000 | (((soff + 0x8000) >> 16) & 0xFFFF), 0x38630000 | (soff & 0xFFFF),
                        0x48000000 | ((0 - (at + 8)) & 0x03FFFFFC))
    sec_text.reloc_hi(at, "x360_stub_names", soff & 0xFFFF)
    sec_text.reloc_lo(at + 4, "x360_stub_names")
    sec_text.reloc(at + 8, "x360_stub_called", coff.REL24)
    obj.define(name, sec_text, at, function=True)
    manifest.append(("stub", name, "0x%06x" % retail_address(name) if retail_address(name) is not None else "-", 12, stubs[name]))
sec_text.data, sec_text.size = bytes(code), len(code)
sec_str.data, sec_str.size = bytes(strings), len(strings)

for a, t in sorted(aliases.items()):
    if a in undefined_set and a not in scheduled and (t in defined or t in scheduled or t in zero_unknown):
        obj.directive("/alternatename:%s=%s" % (a, t))
        manifest.append(("alias", a, "-", 0, "= " + t))

# Thread-local variables: 4 bytes each in the TLS template (both are a long or a pointer), retail value if known.
if tls:
    template = bytearray()
    sec_tls = obj.section(".tls$", coff.DATA_FLAGS, b"", align=4)
    for name in tls:
        rva = retail_address(name)
        inside = rva is not None and 0x11DF600 <= rva < 0x11DF600 + 0x2E9
        obj.define(name, sec_tls, len(template))
        template += bytes(image[rva:rva + 4]) if inside else bytes(4)
        manifest.append(("tls", name, "0x%06x" % rva if rva is not None else "-", 4, "retail value" if inside else "zero"))
    sec_tls.data, sec_tls.size = bytes(template), len(template)

for a, t in sorted(same_datum.items()):
    obj.directive("/alternatename:%s=%s" % (a, t))
    manifest.append(("alias", a, "-", 0, "= " + t))

obj.write(os.path.join(out_dir, "fill.obj"))
with open(os.path.join(out_dir, "manifest.tsv"), "w", encoding="latin-1") as f:
    f.write("kind\tsymbol\tretail_rva\tsize\tnote\n")
    for row in manifest:
        f.write("\t".join(str(x) for x in row) + "\n")
with open(os.path.join(out_dir, "checks.tsv"), "w", encoding="latin-1") as f:
    for row in checks:
        f.write("\t".join(str(x) for x in row) + "\n")
with open(os.path.join(out_dir, "notes.txt"), "w", encoding="latin-1") as f:
    f.write("\n".join(notes + dropped) + ("\n" if notes or dropped else ""))

kinds = {}
for row in manifest:
    kinds[row[0]] = kinds.get(row[0], 0) + 1
print("undefined in: %d   generated: %s" % (len(undefined), ", ".join("%s %d" % kv for kv in sorted(kinds.items()))))
print("data %d bytes, zero %d bytes, %d pointer relocations, %d notes, %d dropped pointers" % (len(data), bss_size, len(data_relocs), len(notes), len(dropped)))
