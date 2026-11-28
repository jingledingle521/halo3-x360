"""Take the data the retail-image copy provides out of the objects that define it.

  objtrim.py <names file> <out dir> <rsp out> <obj or @list> ...

tools/gen.py puts a copy of the retail image's data at the retail addresses (fill.obj) and defines every named
variable and constant there. A unit that defines one of them would keep a second copy that nothing may use. For each
object that defines such names this writes a copy in which

  - those definitions are undefined externals, so every reference - also the unit's own - resolves to the retail
    position, and
  - the object's data sections are packed again without them (the game leaves only a few megabytes outside its fixed
    444 MB block, and the image's code and read-only data have to end before the retail .data address).

Packing moves the remaining external variables of a section; code reaches each of those through a relocation against
its own symbol. File-static variables are reached from one another's addresses, so the part of a section from its
first to its last static is kept as one piece. A section reached through its section symbol is left as it was.
Objects without such names are linked as they are. The response file lists what to link.

scan() is the read side, for gen.py: what every object defines as data, with the bytes, so a definition is only
replaced by the retail copy when its contents are the retail contents.
"""
import os
import struct
import sys

CODE = 0x20
BSS = 0x80
COMDAT = 0x1000
ALIGN_MASK = 0x00F00000


class Obj:
    def __init__(self, b):
        self.b = b
        machine, self.nsec, _, self.symtab, self.nsym, opt, _ = struct.unpack_from("<HHIIIHH", b, 0)
        self.ok = machine == 0x01F2 and self.symtab != 0
        if not self.ok:
            return
        self.strtab = self.symtab + 18 * self.nsym
        self.sections = []
        for k in range(self.nsec):
            o = 20 + opt + 40 * k
            size, raw, rel = struct.unpack_from("<III", b, o + 16)
            nrel = struct.unpack_from("<H", b, o + 32)[0]
            flags = struct.unpack_from("<I", b, o + 36)[0]
            self.sections.append({"o": o, "size": size, "raw": raw, "rel": rel, "nrel": nrel, "flags": flags,
                                  "name": bytes(b[o:o + 8]).rstrip(b"\0")})
        self.syms = []   # (index, name, value, section, storage, naux)
        i = 0
        while i < self.nsym:
            raw = b[self.symtab + 18 * i:self.symtab + 18 * i + 18]
            value, section, _, storage, naux = struct.unpack_from("<IhHBB", raw, 8)
            self.syms.append((i, self.name(raw), value, section, storage, naux))
            i += 1 + naux

    def name(self, raw):
        if raw[:4] == b"\0\0\0\0":
            off = struct.unpack_from("<I", raw, 4)[0]
            return bytes(self.b[self.strtab + off:self.b.index(b"\0", self.strtab + off)]).decode("latin-1")
        return bytes(raw[:8]).rstrip(b"\0").decode("latin-1")

    def relocs(self, s):
        """[(offset in section, symbol index)]"""
        n, at = s["nrel"], s["rel"]
        if s["flags"] & 0x01000000 and n == 0xFFFF:
            n = struct.unpack_from("<I", self.b, at)[0] - 1
            at += 10
        return [struct.unpack_from("<II", self.b, at + 10 * r) for r in range(n)]

    def is_section_symbol(self, x):
        return x[4] == 3 and x[5] >= 1 and x[2] == 0 and 0 < x[3] <= self.nsec and x[1].encode("latin-1") == self.sections[x[3] - 1]["name"]


def scan(paths):
    """name -> {path, bss, comdat, size, data, relocs} for every external the objects define outside code.
    `size` is the distance to the next symbol of the section, `relocs` the offsets (from the symbol) of pointer words."""
    out = {}
    for path in paths:
        o = Obj(open(path, "rb").read())
        if not o.ok:
            continue
        by_section = {}
        for x in o.syms:
            if 0 < x[3] <= o.nsec and not o.is_section_symbol(x):
                by_section.setdefault(x[3], []).append(x)
        for k, members in by_section.items():
            s = o.sections[k - 1]
            if s["flags"] & CODE or s["name"] in (b".drectve", b".pdata", b".xdata") or s["name"].startswith((b".debug", b".CRT", b".tls")):
                continue
            edges = sorted({x[2] for x in members} | {s["size"]})
            rel = None
            for x in members:
                if x[4] != 2 or x[1] in out:
                    continue
                size = edges[edges.index(x[2]) + 1] - x[2] if x[2] < s["size"] else 0
                bss = bool(s["flags"] & BSS)
                if rel is None and not bss:
                    rel = sorted(off for off, _ in o.relocs(s))
                out[x[1]] = {
                    "path": path, "bss": bss, "comdat": bool(s["flags"] & COMDAT), "size": size,
                    "data": None if bss else bytes(o.b[s["raw"] + x[2]:s["raw"] + x[2] + size]),
                    "relocs": set() if bss else {off - x[2] for off in rel if x[2] <= off < x[2] + size},
                }
    return out


def trim(b, names, statics=None):
    """Returns (new bytes or None, bytes of .bss saved, definitions removed).
    statics: {symbol index: new external name} - file-static variables that move to their retail address."""
    o = Obj(b)
    if not o.ok:
        return None, 0, 0
    statics = statics or {}
    removed = [x for x in o.syms if 0 < x[3] <= o.nsec and not o.sections[x[3] - 1]["flags"] & (CODE | COMDAT)
               and ((x[4] == 2 and x[1] in names) or (x[4] == 3 and x[0] in statics and not o.is_section_symbol(x)))]
    if not removed:
        return None, 0, 0
    out = bytearray(b)
    gone = {x[0] for x in removed}
    for x in removed:
        struct.pack_into("<Ih", out, o.symtab + 18 * x[0] + 8, 0, 0)

    used = set()
    for s in o.sections:
        for _, sym in o.relocs(s):
            used.add(sym)

    saved = 0
    for k, s in enumerate(o.sections, 1):
        if s["flags"] & (COMDAT | CODE) or s["flags"] & 0x01000000:
            continue
        mine = [x for x in o.syms if x[3] == k]
        section_syms = [x for x in mine if o.is_section_symbol(x)]
        if not any(x[0] in gone for x in mine):
            continue
        if any(x[0] in used for x in section_syms):
            continue   # reached by offsets from the section itself: leave the layout alone
        bss = bool(s["flags"] & BSS)
        members = [x for x in mine if x not in section_syms]
        edges = sorted({0} | {x[2] for x in members} | {s["size"]})
        align_bits = (s["flags"] & ALIGN_MASK) >> 20
        sec_align = 1 << (align_bits - 1) if align_bits else 16
        # The compiler reaches a file-static variable from the address of another static of the same file (measured:
        # two statics, one relocation), and some statics have no symbol of their own. So everything from the first
        # to the last static of the section stays one rigid piece, holes included. External variables are always
        # reached through their own symbol and can move one by one.
        static_offsets = [x[2] for x in members if x[4] != 2 and x[0] not in gone]
        rigid_lo = min(static_offsets) if static_offsets else None
        # ... to the end of the section: a static without a symbol that follows an external variable is counted to
        # that variable's extent here, and would be deleted with it (found in Xenia: a library lock behind the units'
        # data was overwritten).
        rigid_hi = s["size"] if static_offsets else None
        if 0 not in {x[2] for x in members} and edges[1:]:
            # bytes in front of the first symbol have no name: they can only be reached from a static
            rigid_lo = 0 if rigid_lo is None else 0
            rigid_hi = edges[1] if rigid_hi is None else rigid_hi
        runs = []   # (old offset, size)
        n = 0
        while n < len(edges) - 1:
            off = edges[n]
            if rigid_lo is not None and rigid_lo <= off < rigid_hi:
                runs.append((rigid_lo, rigid_hi - rigid_lo))
                while n < len(edges) - 1 and edges[n] < rigid_hi:
                    n += 1
                continue
            group = [x for x in members if x[2] == off]
            if not (group and all(x[0] in gone for x in group)):
                runs.append((off, edges[n + 1] - off))
            n += 1
        pos = 0
        new_at = {}
        pieces = []   # (old offset, size, new offset)
        for off, size in runs:
            # same position modulo the section's alignment, so every variable keeps the alignment it had
            pos += (off - pos) % sec_align
            pieces.append((off, size, pos))
            for e in edges:
                if off <= e < off + size:
                    new_at[e] = pos + e - off
            pos += size
        new_size = (pos + 3) & ~3
        if new_size > s["size"]:
            continue
        for x in members:
            if x[0] not in gone and x[2] in new_at:
                struct.pack_into("<I", out, o.symtab + 18 * x[0] + 8, new_at[x[2]])
        if not bss:
            # move the kept bytes down inside the section's file area and keep only their relocations
            old = bytes(b[s["raw"]:s["raw"] + s["size"]])
            body = bytearray(new_size)
            for off, size, at in pieces:
                body[at:at + size] = old[off:off + size]
            out[s["raw"]:s["raw"] + new_size] = body
            kept_relocs = []
            for r in range(s["nrel"]):
                off, sym, kind = struct.unpack_from("<IIH", b, s["rel"] + 10 * r)
                for poff, size, at in pieces:
                    if poff <= off < poff + size:
                        kept_relocs.append(struct.pack("<IIH", off - poff + at, sym, kind))
                        break
            for r, raw in enumerate(kept_relocs):
                out[s["rel"] + 10 * r:s["rel"] + 10 * r + 10] = raw
            struct.pack_into("<H", out, s["o"] + 32, len(kept_relocs))
        else:
            saved += s["size"] - new_size
        struct.pack_into("<I", out, s["o"] + 16, new_size)
        for x in section_syms:
            struct.pack_into("<IH", out, o.symtab + 18 * (x[0] + 1), new_size, len(kept_relocs) if not bss else 0)
    # The moved statics become externals under a name of their own (appended to the string table, which ends the file).
    for x in removed:
        if x[4] == 3:
            size = struct.unpack_from("<I", out, o.strtab)[0]
            struct.pack_into("<II", out, o.symtab + 18 * x[0], 0, size)
            out[o.symtab + 18 * x[0] + 16] = 2
            raw = statics[x[0]].encode("latin-1") + b"\0"
            out[o.strtab + size:o.strtab + size] = raw
            struct.pack_into("<I", out, o.strtab, size + len(raw))
    return bytes(out), saved, len(removed)


def scan_statics(paths):
    """[(path, symbol index, name, bss, size, data, relocs, section number, offset)] for every file-static data symbol."""
    out = []
    for path in paths:
        o = Obj(open(path, "rb").read())
        if not o.ok:
            continue
        by_section = {}
        for x in o.syms:
            if 0 < x[3] <= o.nsec and not o.is_section_symbol(x):
                by_section.setdefault(x[3], []).append(x)
        for k, members in by_section.items():
            s = o.sections[k - 1]
            if s["flags"] & (CODE | COMDAT) or s["name"] in (b".drectve", b".pdata", b".xdata") or s["name"].startswith((b".debug", b".CRT", b".tls")):
                continue
            edges = sorted({x[2] for x in members} | {s["size"]})
            bss = bool(s["flags"] & BSS)
            rel = None
            for x in members:
                if x[4] != 3 or x[2] >= s["size"]:
                    continue
                size = edges[edges.index(x[2]) + 1] - x[2]
                if rel is None and not bss:
                    rel = sorted(off for off, _ in o.relocs(s))
                out.append((path, x[0], x[1], bss, size,
                            None if bss else bytes(o.b[s["raw"] + x[2]:s["raw"] + x[2] + size]),
                            set() if bss else {off - x[2] for off in rel if x[2] <= off < x[2] + size}, k, x[2]))
    return out


def move_rdata(b):
    """The units' own read-only data is linked behind the retail copy instead of in front of it: with it in .rdata the
    image's code would end past the address where the retail .data has to start. Its sections are renamed .urdat,
    which link.sh merges into .data. Returns the changed object, or None when it has no .rdata."""
    o = Obj(b)
    if not o.ok:
        return None
    out = None
    for s in o.sections:
        if s["name"] == b".rdata":
            if out is None:
                out = bytearray(b)
            out[s["o"]:s["o"] + 8] = b".urdat\0\0"
        elif s["name"].startswith(b"/"):
            # a long name (.rdata$r and the like) lives in the string table
            at = o.strtab + int(s["name"][1:])
            if bytes(b[at:at + 7]) == b".rdata$":
                if out is None:
                    out = bytearray(b)
                out[at:at + 6] = b".urdat"
    if out is None:
        return None
    for x in o.syms:
        if o.is_section_symbol(x) and x[1] == ".rdata":
            out[o.symtab + 18 * x[0]:o.symtab + 18 * x[0] + 8] = b".urdat\0\0"
    return bytes(out)


def move_rdata_in_library(src, dst):
    """The same for a library: every COFF member's .rdata is renamed in place (the archive's layout does not change)."""
    b = bytearray(open(src, "rb").read())
    if b[:8] != b"!<arch>\n":
        raise SystemExit("objtrim: not a library: " + src)
    pos = 8
    changed = 0
    while pos + 60 <= len(b):
        size = int(bytes(b[pos + 48:pos + 58]).decode().strip() or "0")
        start = pos + 60
        member = bytes(b[start:start + size])
        if len(member) >= 20 and struct.unpack_from("<H", member, 0)[0] == 0x01F2:
            new = move_rdata(member)
            if new is not None:
                b[start:start + size] = new
                changed += 1
        pos = start + size + (size & 1)
    if not os.path.isfile(dst) or open(dst, "rb").read() != bytes(b):
        open(dst, "wb").write(b)
    return changed


def expand(args):
    paths = []
    for a in args:
        if a.startswith("@"):
            paths += [l.strip().strip('"') for l in open(a[1:], encoding="latin-1") if l.strip()]
        else:
            paths.append(a)
    return paths


def main():
    if sys.argv[1] == "--libraries":
        # objtrim.py --libraries <out dir> <lib> ...
        os.makedirs(sys.argv[2], exist_ok=True)
        n = sum(move_rdata_in_library(lib, os.path.join(sys.argv[2], os.path.basename(lib))) for lib in expand(sys.argv[3:]))
        print("objtrim: read-only data of %d library members moved behind the retail copy" % n)
        return
    names = set(open(sys.argv[1], encoding="latin-1").read().split("\n"))
    names.discard("")
    out_dir, rsp = sys.argv[2], sys.argv[3]
    os.makedirs(out_dir, exist_ok=True)
    keep = set()
    lines = []
    total = count = objs = 0
    statics = {}   # path -> {symbol index: new name}
    plan = os.path.join(os.path.dirname(sys.argv[1]), "statics.tsv")
    if os.path.isfile(plan):
        for line in open(plan, encoding="latin-1"):
            f = line.rstrip("\n").split("\t")
            if len(f) == 3:
                statics.setdefault(os.path.normcase(os.path.abspath(f[0])), {})[int(f[1])] = f[2]
    for path in expand(sys.argv[4:]):
        b = open(path, "rb").read()
        new, saved, n = trim(b, names, statics.get(os.path.normcase(os.path.abspath(path))))
        moved = move_rdata(new if new is not None else b)
        if moved is not None:
            new = moved
        if new is None:
            lines.append(path)
            continue
        dst = os.path.join(out_dir, os.path.basename(os.path.dirname(path)) + "__" + os.path.basename(path)).replace("\\", "/")
        keep.add(os.path.basename(dst))
        if not os.path.isfile(dst) or open(dst, "rb").read() != new:
            open(dst, "wb").write(new)
        lines.append(dst)
        total += saved
        count += n
        objs += 1
    for f in os.listdir(out_dir):
        if f not in keep:
            os.remove(os.path.join(out_dir, f))
    with open(rsp, "w", encoding="latin-1", newline="\n") as f:
        f.write("".join('"%s"\n' % l for l in lines))
    print("objtrim: %d definitions taken out of %d objects, %.1f MB of duplicate zero-initialised storage removed" % (count, objs, total / 1048576.0))


if __name__ == "__main__":
    main()
