"""Give the Xbox 360 link the retail image's data, at the retail addresses, and define what is left undefined.

  gen.py TRIAL.log TRIAL.map OUT_DIR

Upstream's console code is written to be linked exactly where the retail image is: it reaches variables through
structs laid over several units' globals, reads constants at fixed offsets from a neighbour, names one variable twice,
and holds tables of plain retail addresses. So this build keeps the retail image's data where it was:

  .rdata   from the end of the import table to the end of the section  -> fill.obj's first .rdata contribution
  .data    from the end of the start-up tables to the end of the section (the part without file content is zeros)
           -> fill.obj's first .data contribution

Every name the metadata gives an address in those ranges is defined at that position. Words of the copy that point at
retail code are relocations to the function of that name in this link (a stub that reports its name where the source
has none); pointers to data need no change, the data being where it was. A unit that defines one of these names
itself is trimmed (tools/objtrim.py) when its definition has the retail contents; when the contents differ the unit's
definition is kept and pointers to it are redirected (reported in notes.txt).

link.sh checks after the link that both copies landed on the retail addresses, and adjusts the padding
(OUT_DIR/pads.txt) until they do.

Also written: stubs for undefined functions, thread-local variables, aliases, the few names without a retail
address; manifest.tsv (one row per generated symbol), checks.tsv (for verify.py), externalize.txt (for objtrim.py),
anchors.txt (the two addresses link.sh checks), notes.txt.
"""
import glob
import os
import re
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import coff
from coffread import defined_externals, library_symbols, relocs_to
from objtrim import scan, scan_statics

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BUILD = os.environ.get("X360_BUILD", os.path.join(ROOT, "build"))
REPO = os.environ.get("HALO3_REPO", os.path.join(ROOT, "upstream"))
BASE = 0x82000000

image = bytearray(open(os.path.join(ROOT, "retail", "default.pe"), "rb").read())


def retail_sections():
    e = struct.unpack_from("<I", image, 0x3C)[0]
    n = struct.unpack_from("<H", image, e + 6)[0]
    o = e + 24 + struct.unpack_from("<H", image, e + 20)[0]
    out = {}
    for k in range(n):
        name = bytes(image[o:o + 8]).rstrip(b"\0").decode()
        vsize, va, rsize = struct.unpack_from("<III", image, o + 8)
        out[name] = (va, vsize, rsize)
        o += 40
    return out


SECTIONS = retail_sections()
TEXT = tuple((SECTIONS[n][0], SECTIONS[n][0] + SECTIONS[n][1]) for n in (".text", "BINK") if n in SECTIONS)


def be32(rva):
    return struct.unpack_from(">I", image, rva)[0]


def in_text(rva):
    return any(lo <= rva < hi for lo, hi in TEXT)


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


# The copied ranges. Before them sit this image's own import table and C run-time start-up tables, which are not the
# retail ones: the retail import table is words of the form 0x00..0x03 xx xx xx, its start-up tables code pointers.
r = SECTIONS[".rdata"][0]
while be32(r) == 0 or (be32(r) >> 24) <= 3:
    r += 4
R0, R1 = r, SECTIONS[".rdata"][0] + SECTIONS[".rdata"][1]
d = SECTIONS[".data"][0]
while be32(d) == 0 or in_text(be32(d) - BASE):
    d += 4
D0, DI, D1 = d, SECTIONS[".data"][0] + SECTIONS[".data"][2], SECTIONS[".data"][0] + SECTIONS[".data"][1]
# The portable configuration (docs/PORTABLE.md) compiles the branches written for any data layout: no retail data is
# copied. Every name the source does not define is then a stub (functions) or zeroed storage (data), as in the PC port.
PORTABLE = os.environ.get("X360_CONFIG", "portable") == "portable"
if PORTABLE:
    R1 = R0
    D1 = DI = D0


def in_r(rva):
    return R0 <= rva < R1


def in_d(rva):
    return D0 <= rva < D1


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

objects = glob.glob(os.path.join(BUILD, "obj", "*.obj")) + glob.glob(os.path.join(BUILD, "xobj", "*.obj"))
library_names = set()
for lib in open(os.path.join(BUILD, "link", "all-libs.txt")).read().splitlines():
    if lib.strip():
        library_names |= library_symbols(lib.strip())
# names another object can link against (the map also lists file-local symbols, which cannot be linked to)
linkable = (defined_externals(objects + glob.glob(os.path.join(BUILD, "link", "*.obj"))) | library_names) - undefined_set
units = scan(objects)   # data definitions of the objects

names = {}       # rva -> [names], in order of trust
spec_names = {}  # rva -> name (a spec's `name` line wins)


def add_name(rva, name):
    lst = names.setdefault(rva, [])
    if name not in lst:
        lst.append(name)


unit_names = {}   # object stem -> {name: rva}: what a unit's own annotations say (for its file-static variables)
for root in (os.path.join(REPO, "tu"), os.path.join(BUILD, "override", "tu")):
    for path in glob.glob(os.path.join(root, "**", "*.cpp"), recursive=True):
        stem = os.path.relpath(path, root).replace("\\", "/")[:-4].replace("/", "__")
        for line in open(path, encoding="latin-1"):
            if line.startswith("// @address "):
                parts = line.split()
                if len(parts) >= 4:
                    add_name(int(parts[2], 16), parts[3])
                    unit_names.setdefault(stem, {})[parts[3]] = int(parts[2], 16)
for line in list(open(os.path.join(REPO, "metadata/matching/data-owners.tsv"), encoding="latin-1"))[1:]:
    f = line.rstrip("\n").split("\t")
    if len(f) >= 6 and f[5] == "0" and f[4]:
        add_name(int(f[0], 16) - BASE, f[4])
function_starts = set()
for line in list(open(os.path.join(REPO, "metadata/judge-inputs/retail-names.tsv"), encoding="latin-1"))[1:]:
    f = line.rstrip("\n").split("\t")
    if len(f) >= 7 and f[6]:
        rva = int(f[0], 16)
        add_name(rva, f[6])
        function_starts.add(rva)
        for alias in (f[10].split(",") if len(f) > 10 and f[10] else []):
            add_name(rva, alias.strip())

WIDTH = {"p": 4, "w": 4, "a": 4, "t": 4, "q": 8, "h": 2, "b": 1, "z": 1}
spec_datums = []   # (name, rva, layout)
aliases = {}       # undefined name -> the name that defines it

for path in sorted(glob.glob(os.path.join(REPO, "port/probe/fill/*.spec"))):
    for line in open(path, encoding="latin-1"):
        f = line.split("#")[0].replace("!", "@").split()   # the specs spell `@` as `!` (ELF assembly)
        if not f:
            continue
        if f[0] == "name" and len(f) == 3:
            rva = int(f[1], 16)
            spec_names[rva - (BASE if rva >= BASE else 0)] = f[2]
        elif f[0] == "pool" and len(f) == 4:
            lo = int(f[2], 16)
            add_name(lo - (BASE if lo >= BASE else 0), f[1])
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
            spec_datums.append((f[1], rva, layout))
            add_name(rva, f[1])

alias_path = os.path.join(REPO, "port/probe/fill/aliases.ld")
# upstream 3363fe1 ("zero-retailfill build") removed port/probe/fill: the source defines that data itself now
if os.path.exists(alias_path):
    for m in re.finditer(r'"([^"]+)"\s*=\s*"([^"]+)"\s*;', open(alias_path, encoding="latin-1").read()):
        aliases[m.group(1).replace("!", "@")] = m.group(2).replace("!", "@")
# The units' own symbol aliases: the PC build gives C-callable names to C++ class members with assembler `.set`
# directives (clang only; e.g. g_rasterizer_device = c_rasterizer::g_device). The same pairs, as alternate names.
SET_ALIAS = re.compile(r'"\.set "\s*_CRT_STRINGIZE\(__USER_LABEL_PREFIX__\)\s*"(\w+),\s*"')
for unit_path in glob.glob(os.path.join(REPO, "tu", "**", "*.cpp"), recursive=True):
    text = open(unit_path, encoding="latin-1").read()
    if ".set " not in text:
        continue
    starts = [m for m in SET_ALIAS.finditer(text)]
    for i, m in enumerate(starts):
        end = starts[i + 1].start() if i + 1 < len(starts) else len(text)
        chunk = text[m.end():end].split(".globl", 1)[0]
        # upstream v0.10 splices a platform prefix macro into the quoted name: "\"" PREFIX "?name\"" -> "\"?name\""
        chunk = re.sub(r'"\\""\s*\w+\s*"', '"\\"', chunk)
        targets = re.findall(r'\\"([^"\\]+)\\"', chunk)
        targets = [t for t in targets if "@@0PE" not in t and "@@2PE" not in t] or targets   # the 32-bit spelling
        if targets:
            aliases.setdefault(m.group(1), targets[-1])
# This build's own alternate names (aliases.txt), for functions the installed XDK provides under another name.
for line in open(os.path.join(ROOT, "aliases.txt"), encoding="utf-8"):
    line = line.split("#")[0].strip()
    if "=" in line:
        aliases[line.split("=", 1)[0].strip()] = line.split("=", 1)[1].strip()

name_to_rva = {}
for rva, n in spec_names.items():
    name_to_rva.setdefault(n, rva)
for rva, lst in names.items():
    for n in lst:
        name_to_rva.setdefault(n, rva)


# One variable, a C name and a C++ name: the metadata records a global under its plain name, and a unit may define it
# as a C++ global while another refers to it as extern "C" (or the other way round). Both are the retail variable.
plain_cxx = {}
for sym in units:
    if sym.startswith("?") and not sym.startswith("??") and "@@3" in sym and sym not in name_to_rva:
        plain_cxx.setdefault(sym[1:].split("@")[0], []).append(sym)
for plain, syms in plain_cxx.items():
    if len(syms) == 1 and plain in name_to_rva and plain not in units:
        add_name(name_to_rva[plain], syms[0])
        name_to_rva[syms[0]] = name_to_rva[plain]


def candidates(rva):
    return ([spec_names[rva]] if rva in spec_names else []) + names.get(rva, [])


# ---- which names live in the retail copy -----------------------------------------------------------------------
notes = []
data_names = {}    # name -> rva, defined in the copy
externalize = set()
kept = {}          # rva -> the unit's own symbol (contents differ from the retail image)


def same_contents(u, rva):
    end = R1 if in_r(rva) else DI
    data = u["data"]
    n = len(data)
    retail = bytes(image[rva:min(rva + n, end)]).ljust(n, b"\0") if rva < end else bytes(n)
    if data == retail:
        return True
    skip = set()
    for off in u["relocs"]:
        skip.update(range(off, off + 4))
    return all(data[i] == retail[i] or i in skip for i in range(n))


for rva in sorted(set(names) | set(spec_names)):
    if not (in_r(rva) or in_d(rva)):
        continue
    for n in candidates(rva):
        if n in data_names or is_function_name(n) is True:
            continue
        u = units.get(n)
        if u is None:
            if n in library_names and n not in undefined_set:
                continue   # the installed XDK's own data: its size and meaning belong to this XDK, not the retail one
            data_names[n] = rva
        elif u["comdat"]:
            continue       # constants and tables the compiler emits per unit; the linker keeps one of its own
        elif u["bss"] or same_contents(u, rva):
            data_names[n] = rva
            externalize.add(n)
        else:
            kept.setdefault(rva, n)
            notes.append("%s: the unit's definition differs from the retail bytes at 0x%06x; the unit's is used" % (n, rva))

# File-static variables: other units read them at their retail address (through a struct laid over them, or under an
# extern name of their own), so a static whose unit annotates its address moves there too, under a name of its own.
# The compiler reaches statics from one another's addresses; that stays right because the retail image has the same
# statics at the same distances (the units are written to compile to the retail objects).
static_moves = []   # (object path, symbol index, new name)
static_kept = 0
static_sections = {}   # (object, section) -> [(index, name, rva, offset, bss, data, relocs)]
for path, index, name, bss, size, data, rel, section, offset in scan_statics(objects):
    stem = os.path.basename(path)[:-4]
    rva = unit_names.get(stem, {}).get(name)
    if rva is None and name in undefined_set:
        # no annotation in its own unit, but other units refer to it by this name and nothing defines that name:
        # it is this static they mean (in the retail image, the variable at the name's address)
        rva = name_to_rva.get(name)
    if rva is not None and (in_r(rva) or in_d(rva)):
        static_sections.setdefault((path, section), []).append((index, name, rva, offset, bss, data, rel))
for (path, section), members in sorted(static_sections.items()):
    stem = os.path.basename(path)[:-4]
    # Only when the unit lays these statics out as the retail image does (one base for all of them): otherwise a
    # static the compiler reaches from another's address would be looked for at the wrong distance.
    bases = {rva - offset for _, _, rva, offset, _, _, _ in members}
    same = all(bss or same_contents({"data": data, "relocs": rel}, rva) for _, _, rva, _, bss, data, rel in members)
    if len(bases) != 1 or not same:
        static_kept += len(members)
        notes.append("statics of %s (%s): %s; left in the unit" % (stem, ", ".join(m[1] for m in members[:4]) + (" ..." if len(members) > 4 else ""),
                                                             "laid out differently from the retail image" if len(bases) != 1 else "contents differ from the retail bytes"))
        continue
    for index, name, rva, offset, bss, data, rel in members:
        new_name = "x360s@%s@%s@%d" % (stem, name, index)
        static_moves.append((path, index, new_name))
        data_names[new_name] = rva

# ---- what the link leaves undefined ----------------------------------------------------------------------------
obj_relocs = relocs_to(objects, undefined_set)
stubs = {}          # function name -> why
zero_unknown = []   # data names with no usable retail address
tls = []
same_datum = {}
cxx_data = {}
for sym in linkable:
    if sym.startswith("?") and not sym.startswith("??") and "@@3" in sym:
        cxx_data.setdefault(sym[1:].split("@")[0], []).append(sym)
joined = []      # (size, [(name, offset)]) from joined-symbols.txt, for blocks the link wants
joined_names = set()
for line in open(os.path.join(ROOT, "joined-symbols.txt"), encoding="utf-8"):
    f = line.split("#")[0].split()
    if len(f) >= 2:
        members = [(m.split("@")[0], int(m.split("@")[1], 0)) for m in f[1:]]
        if any(n in undefined_set for n, _ in members):
            joined.append((int(f[0], 0), members))
            joined_names.update(n for n, _ in members)


def retail_address(name):
    rva = name_to_rva.get(name)
    if rva is None and name.startswith("?") and "@@3" in name:
        rva = name_to_rva.get(name[1:].split("@")[0])   # a C++ global the metadata records under its plain name
    return rva


def want_data(name):
    """Make a data name available: in the copy when it has an address there, else as zeroed storage."""
    if name in data_names or name in linkable or name in zero_unknown or name in joined_names:
        return
    rva = retail_address(name)
    if rva is not None and (in_r(rva) or in_d(rva)):
        data_names[name] = rva
    else:
        zero_unknown.append(name)
        if rva is not None:
            notes.append("%s: retail address 0x%06x is outside the copied data; given zeroed storage" % (name, rva))


for name in undefined:
    if name in joined_names or name in data_names:
        continue
    if 0x0F in obj_relocs.get(name, ()):   # SECREL16: a __declspec(thread) variable
        tls.append(name)
        continue
    if name in aliases:
        t = aliases[name]
        if t in linkable or t in undefined_set or retail_address(t) is not None:
            continue
    rva = retail_address(name)
    func = is_function_name(name)
    if func is None:
        func = in_text(rva) if rva is not None else coff.REL24 in obj_relocs.get(name, ())
    if func:
        stubs.setdefault(name, "undefined in source")
    elif rva is None and not name.startswith("?") and len(cxx_data.get(name, ())) == 1:
        same_datum[name] = cxx_data[name][0]   # a C name for a datum the source defines once as a C++ global
    else:
        want_data(name)

for a, t in aliases.items():
    if a in undefined_set and t not in linkable and is_function_name(t) is not True and not (retail_address(t) is not None and in_text(retail_address(t))):
        want_data(t)

# ---- the copy's pointers ---------------------------------------------------------------------------------------
relocs = {}        # rva -> (symbol, displacement)
plain = set()      # rvas of words a spec declares to be plain numbers
zeroed = []        # rvas of bytes a spec zeroes
static_targets = 0


def function_symbol(rva, where):
    global static_targets
    cands = [n for n in candidates(rva) if is_function_name(n) is not False]
    for n in cands:
        if n in linkable:
            return n
    if cands:
        n = cands[0]
        stubs.setdefault(n, "pointed to by the retail data at %s" % where)
        return n
    n = "retail_fn_%06x" % rva
    stubs.setdefault(n, "unnamed retail function, pointed to by the retail data at %s" % where)
    return n


for sym, rva, layout in spec_datums:
    if not (in_r(rva) or in_d(rva)):
        continue
    off = rva
    for kind, target in layout:
        w = WIDTH[kind]
        if kind == "z":
            zeroed.append(off)
        elif kind == "t" and target:
            if target not in linkable and target not in data_names:
                trva = retail_address(target)
                if is_function_name(target) is True or (trva is not None and in_text(trva)) or trva is None:
                    stubs.setdefault(target, "named by a fill spec slot of %s" % sym)
                else:
                    want_data(target)
            relocs[off] = (target, 0)
        elif kind in ("w", "q", "h", "b"):
            plain.update(range(off & ~3, off + w, 4))
        off += w

# Every function start the metadata or the retail image knows: named functions (annotations, retail-names.tsv, specs)
# and the entries of the retail function table (.pdata; leaf functions have none).
for rva in list(names) + list(spec_names):
    if in_text(rva):
        function_starts.add(rva)
pva, psize = SECTIONS[".pdata"][0], SECTIONS[".pdata"][1]
for o in range(pva, pva + psize - 7, 8):
    begin = be32(o) - BASE
    if in_text(begin):
        function_starts.add(begin)
unknown_code = 0   # words that point into retail code but not at a known function start (switch tables; left as they are)
for lo, hi in ((R0, R1), (D0, DI)):
    for off in range((lo + 3) & ~3, hi - 3, 4):
        if off in relocs or off in plain:
            continue
        t = be32(off) - BASE
        if t in kept:
            relocs[off] = (kept[t], 0)
        elif in_text(t) and t in function_starts:
            relocs[off] = (function_symbol(t, "0x%06x" % off), 0)
        elif in_text(t) and t % 4 == 0:
            unknown_code += 1

# ---- emit ------------------------------------------------------------------------------------------------------
pads = {"rdata": 0, "data": 0, "text": 0}
pads_path = os.path.join(out_dir, "pads.txt")
if os.path.isfile(pads_path):
    for line in open(pads_path):
        f = line.split()
        if len(f) == 2 and f[0] in pads:
            pads[f[0]] = int(f[1], 0)
if PORTABLE:
    pads = {"rdata": 0, "data": 0, "text": 0}

obj = coff.Coff()
manifest = []
checks = []

for z in zeroed:
    image[z] = 0


def region(section_name, flags, lo, hi, content_hi, lead, anchor):
    body = bytearray(lead) + bytearray(image[lo:content_hi]) + bytearray(hi - content_hi)
    rel = []
    for off in sorted(o for o in relocs if lo <= o < content_hi):
        sym, disp = relocs[off]
        struct.pack_into(">I", body, lead + off - lo, disp & 0xFFFFFFFF)
        rel.append((lead + off - lo, sym))
        checks.append(("ptr", anchor, off - lo, sym, disp))
    sec = obj.section(section_name, flags, bytes(body), align=16)
    obj.define(anchor, sec, lead)
    for n, rva in data_names.items():
        if lo <= rva < hi:
            obj.define(n, sec, lead + rva - lo)
            checks.append(("at", n, 0, anchor, rva - lo))
            manifest.append(("retail", n, "0x%06x" % rva, 0, "replaces the unit's definition" if n in externalize else "not defined by a unit"))
    for off, sym in rel:
        sec.reloc(off, sym, coff.ADDR32)
    return len(rel)


n_r = region(".rdata", coff.RDATA_FLAGS, R0, R1, R1, pads["rdata"], "x360_retail_rdata")
n_d = region(".data", coff.DATA_FLAGS, D0, D1, DI, pads["data"], "x360_retail_data")
with open(os.path.join(out_dir, "anchors.txt"), "w", newline="\n") as f:
    f.write("x360_retail_rdata %08x\nx360_retail_data %08x\n" % (BASE + R0, BASE + D0))
for rva, n in sorted(kept.items()):
    manifest.append(("kept", n, "0x%06x" % rva, 0, "the unit's own definition; contents differ from the retail image"))

# ---- portable configuration: retail data the source does not define yet (upstream's port/probe/fill specs) ------
# The PC port's running (probe) link defines these from the retail image with retailfill: each datum with its retail
# contents, wherever the linker puts it, pointers relocated to the build's symbols; a `pool` is one block of the retail
# read-only words with the word-only datums inside it named at their retail offsets. The console is big-endian, so the
# words are the retail bytes as they are, and a vtable slot (`t`) is an ordinary function pointer.
portable_fill = 0
if PORTABLE:
    image_rdata = SECTIONS[".rdata"]
    image_data = SECTIONS[".data"]

    def in_rdata(rva):
        return image_rdata[0] <= rva < image_rdata[0] + image_rdata[1]

    def in_datai(rva):
        return image_data[0] <= rva < image_data[0] + image_data[2]

    sizes = {n: sum(WIDTH[k] for k, _ in layout) for n, _, layout in spec_datums}
    by_name = {n: (rva, layout) for n, rva, layout in spec_datums}
    pools = []
    for path in sorted(glob.glob(os.path.join(REPO, "port/probe/fill/*.spec"))):
        for line in open(path, encoding="latin-1"):
            f = line.split("#")[0].replace("!", "@").split()
            if len(f) == 4 and f[0] == "pool":
                lo, hi = int(f[2], 16), int(f[3], 16)
                pools.append((f[1], lo - (BASE if lo >= BASE else 0), hi - (BASE if hi >= BASE else 0)))
    in_pool = {}   # datum name -> (pool, offset): word-only datums inside a pool
    for n, rva, layout in spec_datums:
        for pool, lo, hi in pools:
            if lo <= rva < hi and all(k == "w" for k, _ in layout):
                in_pool[n] = (pool, rva - lo)
    # Retail addresses the source writes as numbers (`(T *)0x8273d318`) are symbols in the portable configuration
    # (tools/prepare.py: x360_retail_<address>). Each is what the retail image had there: the function or the variable
    # of that name in this link, a fill datum, or an offset in a relocatable copy of the retail read-only, initialized
    # or zero-initialized data.
    LITERAL = re.compile(r"x360_retail_([0-9a-f]{8})$")
    literal_at = {}     # name -> (section key, offset); keys: ("datum", name) ("pool", name) ("data",) ("bss",)
    literal_alias = {}  # name -> symbol
    data_lo, data_init = image_data[0], image_data[0] + image_data[2]
    bss_hi = image_data[0] + image_data[1]
    bss_need = 0
    for n in [x for x in zero_unknown if LITERAL.match(x)]:
        t = int(LITERAL.match(n).group(1), 16) - BASE
        linked = [c for c in candidates(t) if c in linkable]
        if in_text(t):
            literal_alias[n] = function_symbol(t, n)
        elif linked:
            literal_alias[n] = linked[0]
        else:
            holder = next(((dn, drva) for dn, drva, dl in spec_datums if drva <= t < drva + sizes[dn] and dn not in linkable), None)
            if holder and holder[0] in in_pool:   # a word datum the pool holds: its offset in the pool
                pool, off = in_pool[holder[0]]
                literal_at[n] = (("pool", pool), off + t - holder[1])
            elif holder:
                literal_at[n] = (("datum", holder[0]), t - holder[1])
            elif any(lo <= t < hi for _, lo, hi in pools):
                pool, lo, hi = next(pl for pl in pools if pl[1] <= t < pl[2])
                literal_at[n] = (("pool", pool), t - lo)
            elif data_lo <= t < data_init:
                literal_at[n] = (("data",), t - data_lo)
            elif data_init <= t < bss_hi:
                literal_at[n] = (("bss",), t - data_init)
                bss_need = max(bss_need, t - data_init + 0x1000)
            else:
                notes.append("%s: retail address outside the image's data; zeroed storage" % n)
    wanted = [n for n in zero_unknown if n in by_name or n in in_pool]
    wanted += [k[1] for k, _ in literal_at.values() if k[0] == "datum" and k[1] not in wanted]
    queue = list(wanted)
    filled = set()
    pools_used = set()
    fill_relocs = {}   # name -> [(offset, symbol, displacement)]
    fill_bytes = {}

    def datum_at(t):
        """(symbol, displacement) for a retail data address: a spec datum (or a pool) holding it, or a named datum
        the link defines."""
        for n, rva, layout in spec_datums:
            if rva <= t < rva + sizes[n] and n not in linkable:
                if n in in_pool:
                    pool, off = in_pool[n]
                    pools_used.add(pool)
                    return pool, off + t - rva
                if n not in filled and n not in queue:
                    queue.append(n)
                return n, t - rva
        for n in candidates(t):
            if n in linkable:
                return n, 0
        for pool, lo, hi in pools:
            if lo <= t < hi:
                pools_used.add(pool)
                return pool, t - lo
        return None

    while queue:
        n = queue.pop(0)
        if n in filled or n in linkable:
            continue
        filled.add(n)
        if n in in_pool:
            pools_used.add(in_pool[n][0])
            continue
        rva, layout = by_name[n]
        body = bytearray(image[rva:rva + sizes[n]])
        rel = []
        off = 0
        for k, target in layout:
            w = WIDTH[k]
            if k == "z":
                body[off] = 0
            elif k in ("p", "a", "t") and w == 4:
                v = be32(rva + off)
                t = v - BASE
                sym = None
                if k == "t" and target:
                    sym = (target, 0)
                    if target not in linkable:
                        stubs.setdefault(target, "named by a fill spec slot of %s" % n)
                elif v == 0:
                    pass
                elif in_text(t):
                    if t in function_starts or k != "a":
                        sym = (function_symbol(t, n), 0)
                elif in_rdata(t) or in_datai(t):
                    sym = datum_at(t)
                    if sym is None and k != "a":
                        notes.append("%s+0x%x: retail pointer 0x%08x to unnamed data; left as it is" % (n, off, v))
                if sym is not None:
                    struct.pack_into(">I", body, off, sym[1] & 0xFFFFFFFF)
                    rel.append((off, sym[0]))
            off += w
        fill_bytes[n] = body
        fill_relocs[n] = rel

    datum_sections = {}
    for _, (k, _o) in literal_at.items():
        if k[0] == "pool":
            pools_used.add(k[1])
    # Undefined data with a retail address the metadata knows (an `// @address` annotation or retail-names.tsv) but
    # no fill spec: the console branch took it from the retail image by address. Filled the same way, its size up to
    # the next known name (at most 4 KiB), every word that points into retail code or data relocated: into itself,
    # to the function or datum of that name, or into the pools and blocks above.
    known = sorted(set(names) | set(spec_names) | {r for _, r, _ in spec_datums})
    annotated_fill = 0
    for n in [x for x in zero_unknown if x not in filled and x not in by_name and not LITERAL.match(x)]:
        rva = retail_address(n)
        if rva is None or not (in_rdata(rva) or data_lo <= rva < data_init):
            continue
        import bisect
        i = bisect.bisect_right(known, rva)
        end = known[i] if i < len(known) else rva + 0x1000
        end = min(end, rva + 0x1000, data_init if rva >= data_lo else image_rdata[0] + image_rdata[1])
        if end <= rva:
            continue
        body = bytearray(image[rva:end])
        rel = []
        for off in range(0, len(body) - 3, 4):
            v = be32(rva + off)
            t = v - BASE
            sym = None
            if v == 0:
                continue
            if in_text(t) and t in function_starts:
                sym = (function_symbol(t, n), 0)
            elif rva <= t < end:
                sym = (n, t - rva)
            elif in_rdata(t) or in_datai(t):
                sym = datum_at(t)
            if sym is not None:
                struct.pack_into(">I", body, off, sym[1] & 0xFFFFFFFF)
                rel.append((off, sym[0]))
        fill_bytes[n] = body
        fill_relocs[n] = rel
        by_name[n] = (rva, [("a", None)] * (len(body) // 4))
        filled.add(n)
        annotated_fill += 1
    while queue:   # datums the annotated fills point at
        n = queue.pop(0)
        if n in filled or n in linkable or n in in_pool:
            continue
        filled.add(n)
        rva, layout = by_name[n]
        body = bytearray(image[rva:rva + sizes[n]])
        fill_bytes[n] = body
        fill_relocs[n] = []
    print("annotated fill: %d datums from their retail address" % annotated_fill)

    for n in sorted(fill_bytes):
        rva = by_name[n][0]
        sec = obj.section(".rdata" if in_rdata(rva) and not fill_relocs[n] else ".data",
                          coff.RDATA_FLAGS if in_rdata(rva) and not fill_relocs[n] else coff.DATA_FLAGS,
                          bytes(fill_bytes[n]), align=16)
        obj.define(n, sec, 0)
        datum_sections[n] = sec
        for off, sym in fill_relocs[n]:
            sec.reloc(off, sym, coff.ADDR32)
        manifest.append(("fill", n, "0x%06x" % rva, len(fill_bytes[n]), "retail contents (port/probe/fill)"))
        portable_fill += 1
    for pool, lo, hi in pools:
        if pool not in pools_used and not any(in_pool[n][0] == pool for n in filled if n in in_pool):
            continue
        sec = obj.section(".rdata", coff.RDATA_FLAGS, bytes(image[lo:hi]), align=16)
        obj.define(pool, sec, 0)
        datum_sections[pool] = sec
        for n, (pl, off) in in_pool.items():
            if pl == pool and n not in linkable:
                obj.define(n, sec, off)
                filled.add(n)
        manifest.append(("pool", pool, "0x%06x" % lo, hi - lo, "retail read-only words, constant-pool names inside"))
        portable_fill += 1
    # the retail initialized data, relocatable: code pointers to this build's functions; zero-initialized data as zeros
    if any(k[0] == "data" for k, _ in literal_at.values()):
        body = bytearray(image[data_lo:data_init])
        sec = obj.section(".data", coff.DATA_FLAGS, bytes(body), align=16)
        obj.define("x360_retail_data_block", sec, 0)
        n_code = 0
        for off in range(0, len(body) - 3, 4):
            t = be32(data_lo + off) - BASE
            if in_text(t) and t in function_starts:
                sec.reloc(off, function_symbol(t, "retail .data 0x%06x" % (data_lo + off)), coff.ADDR32)
                struct.pack_into(">I", body, off, 0)
                n_code += 1
        sec.data = bytes(body)
        datum_sections[("data",)] = sec
        manifest.append(("block", "x360_retail_data_block", "0x%06x" % data_lo, len(body), "retail initialized data, %d code pointers relocated" % n_code))
    if bss_need:
        sec = obj.section(".bss", coff.BSS_FLAGS, b"", size=bss_need, align=16)
        obj.define("x360_retail_bss_block", sec, 0)
        datum_sections[("bss",)] = sec
        manifest.append(("block", "x360_retail_bss_block", "0x%06x" % data_init, bss_need, "zeroed, for retail zero-initialized addresses"))
    for n, (k, off) in literal_at.items():
        sec = datum_sections.get(k if k[0] in ("data", "bss") else k[1])
        if sec is None:
            # A retail address the source names must resolve: a zeroed stand-in reads as wrong data, silently (found:
            # the GPU particles' default constants, x360_retail_820249f4, were zeros).
            raise SystemExit("gen.py: %s: no section for %r" % (n, k))
        obj.define(n, sec, off)
        filled.add(n)
        manifest.append(("literal", n, "-", 0, "%s+0x%x" % ("/".join(k), off)))
    for n, sym in literal_alias.items():
        aliases[n] = sym
        filled.add(n)
        manifest.append(("literal", n, "-", 0, "= " + sym))
    zero_unknown = [n for n in zero_unknown if n not in filled]
    print("portable fill: %d datums and pools from the retail image (port/probe/fill), %d names left zero"
          % (portable_fill, len(zero_unknown)))

bss_size = 0
bss_syms = []
for name in zero_unknown:
    bss_size += (-bss_size) % 16
    bss_syms.append((name, bss_size))
    bss_size += 0x1000
    manifest.append(("zero-unknown", name, "-", 0x1000, "no retail address in the copied data: 4 KiB of zeros"))
for size, members in joined:
    bss_size += (-bss_size) % 16
    for n, off in members:
        if n not in linkable:
            bss_syms.append((n, bss_size + off))
            manifest.append(("joined", n, "-", size, "zeroed block shared with " + ", ".join(m for m, _ in members if m != n)))
    bss_size += size
sec_bss = obj.section(".bss", coff.BSS_FLAGS, b"", size=bss_size, align=16)
for n, off in bss_syms:
    obj.define(n, sec_bss, off)

# Function stubs: r3 = the function's name, then x360_stub_called (tools/x360_runtime.c), which reports it and stops.
# The padding that moves .data onto its retail address is in front of them.
strings = bytearray()
code = bytearray(pads["text"])
sec_text = obj.section(".text", coff.TEXT_FLAGS, b"", align=4)
sec_str = obj.section(".urdat", coff.RDATA_FLAGS, b"", align=4)   # linked behind the retail copy, like the units' own read-only data
obj.define("x360_stub_names", sec_str, 0, external=False)
thunk_names = set()
if os.path.isfile(os.path.join(ROOT, "thunks.txt")):
    for line in open(os.path.join(ROOT, "thunks.txt"), encoding="utf-8"):
        line = line.split("#")[0].strip()
        if "=" in line:
            thunk_names.add(line.split("=", 1)[0].strip())
for name in sorted(stubs):
    if name in linkable or name in data_names or name in thunk_names:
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
    rva = retail_address(name)
    manifest.append(("stub", name, "0x%06x" % rva if rva is not None else "-", 12, stubs[name]))
# thunks.txt: names the installed XDK defines with another meaning than the game's; a branch to the right function.
thunk_path = os.path.join(ROOT, "thunks.txt")
if os.path.isfile(thunk_path):
    for line in open(thunk_path, encoding="utf-8"):
        line = line.split("#")[0].strip()
        if "=" not in line:
            continue
        name, target = (x.strip() for x in line.split("=", 1))
        if name in obj.index and obj.symbols[obj.index[name]][2] != 0:
            raise SystemExit("thunks.txt: %s is already generated" % name)
        at = len(code)
        code += struct.pack(">I", 0x48000000 | ((0 - at) & 0x03FFFFFC))
        sec_text.reloc(at, target, coff.REL24)
        obj.define(name, sec_text, at, function=True)
        manifest.append(("thunk", name, "-", 4, "-> " + target))
sec_text.data, sec_text.size = bytes(code), len(code)
sec_str.data, sec_str.size = bytes(strings), len(strings)

for a, t in sorted(aliases.items()):
    if a in undefined_set and a not in data_names and (t in linkable or t in data_names or t in zero_unknown or t in stubs):
        obj.directive("/alternatename:%s=%s" % (a, t))
        manifest.append(("alias", a, "-", 0, "= " + t))

# Thread-local variables: 4 bytes each in the TLS template (both are a long or a pointer), retail value if known.
if tls:
    tls_va, tls_size = SECTIONS[".tls"][0], SECTIONS[".tls"][1]
    template = bytearray()
    sec_tls = obj.section(".tls$", coff.DATA_FLAGS, b"", align=4)
    for name in tls:
        rva = retail_address(name)
        inside = rva is not None and tls_va <= rva < tls_va + tls_size
        obj.define(name, sec_tls, len(template))
        template += bytes(image[rva:rva + 4]) if inside else bytes(4)
        manifest.append(("tls", name, "0x%06x" % rva if rva is not None else "-", 4, "retail value" if inside else "zero"))
    sec_tls.data, sec_tls.size = bytes(template), len(template)

for a, t in sorted(same_datum.items()):
    obj.directive("/alternatename:%s=%s" % (a, t))
    manifest.append(("alias", a, "-", 0, "= " + t))

obj.write(os.path.join(out_dir, "fill.obj"))
with open(os.path.join(out_dir, "statics.tsv"), "w", encoding="latin-1", newline="\n") as f:
    f.write("".join("%s\t%d\t%s\n" % m for m in static_moves))
with open(os.path.join(out_dir, "externalize.txt"), "w", encoding="latin-1", newline="\n") as f:
    f.write("".join(n + "\n" for n in sorted(externalize)))
with open(os.path.join(out_dir, "manifest.tsv"), "w", encoding="latin-1") as f:
    f.write("kind\tsymbol\tretail_rva\tsize\tnote\n")
    for row in manifest:
        f.write("\t".join(str(x) for x in row) + "\n")
with open(os.path.join(out_dir, "checks.tsv"), "w", encoding="latin-1") as f:
    for row in checks:
        f.write("\t".join(str(x) for x in row) + "\n")
with open(os.path.join(out_dir, "notes.txt"), "w", encoding="latin-1") as f:
    f.write("\n".join(notes) + ("\n" if notes else ""))

kinds = {}
for row in manifest:
    kinds[row[0]] = kinds.get(row[0], 0) + 1
print("undefined in: %d   generated: %s" % (len(undefined), ", ".join("%s %d" % kv for kv in sorted(kinds.items()))))
print("retail data copy: .rdata 0x%06x..0x%06x (%d code pointers), .data 0x%06x..0x%06x (%d code pointers); "
      "%d names, %d unit definitions replaced, %d kept; %d words into code that are not function starts; %d notes"
      % (R0, R1, n_r, D0, D1, n_d, len(data_names), len(externalize), len(kept), unknown_code, len(notes)))
print("file statics moved to their retail address: %d (%d left in their unit: laid out or filled differently)" % (len(static_moves), static_kept))
