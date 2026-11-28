"""Take the variables the retail-data mirror provides out of the objects that define them.

  objtrim.py <names file> <out dir> <rsp out> <obj or @list> ...

tools/gen.py places every named variable of the retail image's zero-initialised data in one block at the retail
layout (fill.obj). A unit that defines such a variable would keep a second, dead copy of it; the game leaves only a
few megabytes outside its fixed 444 MB block, so ten megabytes of dead copies do not fit. For each object that
defines mirrored variables this writes a copy in which

  - those definitions are undefined externals (the references now resolve to the mirror), and
  - the object's .bss sections are packed again without them.

Packing moves the remaining variables of a .bss section. That is safe because code reaches each through a relocation
against its own symbol; a section that is reached through its section symbol (an offset the tool cannot see) is left
exactly as it was. Objects without mirrored variables are used as they are. The response file lists what to link.
"""
import os
import struct
import sys

BSS = 0x80
COMDAT = 0x1000
ALIGN_MASK = 0x00F00000


def trim(b, names):
    """Returns (new bytes or None, bytes saved, variables removed)."""
    machine, nsec, _, symtab, nsym, opt, _ = struct.unpack_from("<HHIIIHH", b, 0)
    if machine != 0x01F2 or symtab == 0:
        return None, 0, 0
    sec_at = 20 + opt
    strtab = symtab + 18 * nsym

    def sym_name(raw):
        if raw[:4] == b"\0\0\0\0":
            off = struct.unpack_from("<I", raw, 4)[0]
            return bytes(b[strtab + off:b.index(b"\0", strtab + off)]).decode("latin-1")
        return bytes(raw[:8]).rstrip(b"\0").decode("latin-1")

    sections = []
    for k in range(nsec):
        o = sec_at + 40 * k
        size, raw, rel = struct.unpack_from("<III", b, o + 16)
        nrel = struct.unpack_from("<H", b, o + 32)[0]
        flags = struct.unpack_from("<I", b, o + 36)[0]
        sections.append({"o": o, "size": size, "rel": rel, "nrel": nrel, "flags": flags, "name": bytes(b[o:o + 8]).rstrip(b"\0")})

    syms = []   # (index, name, value, section, storage, naux)
    i = 0
    while i < nsym:
        raw = b[symtab + 18 * i:symtab + 18 * i + 18]
        value, section, _, storage, naux = struct.unpack_from("<IhHBB", raw, 8)
        syms.append((i, sym_name(raw), value, section, storage, naux))
        i += 1 + naux

    removed = [s for s in syms if s[4] == 2 and 0 < s[3] <= nsec and sections[s[3] - 1]["flags"] & BSS and s[1] in names]
    if not removed:
        return None, 0, 0
    out = bytearray(b)
    gone = {s[0] for s in removed}
    for idx, name, value, section, storage, naux in removed:
        struct.pack_into("<Ih", out, symtab + 18 * idx + 8, 0, 0)

    # which symbols relocations use
    used = set()
    for s in sections:
        for r in range(s["nrel"]):
            used.add(struct.unpack_from("<I", b, s["rel"] + 10 * r + 4)[0])

    saved = 0
    for k, s in enumerate(sections, 1):
        if not s["flags"] & BSS or s["flags"] & COMDAT:
            continue
        mine = [x for x in syms if x[3] == k]
        section_syms = [x for x in mine if x[4] == 3 and x[5] >= 1 and x[2] == 0 and x[1].encode("latin-1") == s["name"]]
        if not any(x[0] in gone for x in mine):
            continue
        if any(x[0] in used for x in section_syms):
            continue   # reached by offsets from the section itself: leave the layout alone
        members = [x for x in mine if x not in section_syms]
        edges = sorted({x[2] for x in members} | {s["size"]})
        align_bits = (s["flags"] & ALIGN_MASK) >> 20
        sec_align = 1 << (align_bits - 1) if align_bits else 16
        pos = 0
        new_at = {}
        for off in edges[:-1]:
            group = [x for x in members if x[2] == off]
            if all(x[0] in gone for x in group):
                continue
            size = edges[edges.index(off) + 1] - off
            a = (off & -off) if off else sec_align
            a = max(1, min(a, sec_align))
            pos = (pos + a - 1) & ~(a - 1)
            new_at[off] = pos
            pos += size
        for x in members:
            if x[0] not in gone:
                struct.pack_into("<I", out, symtab + 18 * x[0] + 8, new_at[x[2]])
        new_size = (pos + 3) & ~3
        if new_size > s["size"]:
            raise SystemExit("objtrim: packing grew a section")
        saved += s["size"] - new_size
        struct.pack_into("<I", out, s["o"] + 16, new_size)
        for x in section_syms:
            struct.pack_into("<I", out, symtab + 18 * (x[0] + 1), new_size)
    return bytes(out), saved, len(removed)


def main():
    names = set(open(sys.argv[1], encoding="latin-1").read().split("\n"))
    names.discard("")
    out_dir, rsp = sys.argv[2], sys.argv[3]
    os.makedirs(out_dir, exist_ok=True)
    keep = set()
    lines = []
    total = count = objs = 0
    paths = []
    for a in sys.argv[4:]:
        if a.startswith('@'):
            paths += [l.strip().strip('"') for l in open(a[1:], encoding='latin-1') if l.strip()]
        else:
            paths.append(a)
    for path in paths:
        b = open(path, "rb").read()
        new, saved, n = trim(b, names)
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
    print("objtrim: %d variables taken out of %d objects, %.1f MB of duplicate storage removed" % (count, objs, total / 1048576.0))


if __name__ == "__main__":
    main()
