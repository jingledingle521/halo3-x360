"""Read relocations out of Xbox 360 COFF objects."""
import struct


def relocs_to(paths, wanted):
    """{symbol: set of relocation types} over the objects, for the external symbols in `wanted`."""
    found = {}
    for path in paths:
        b = open(path, "rb").read()
        if len(b) < 20:
            continue
        machine, nsec, _, symtab, nsym, opt, _ = struct.unpack_from("<HHIIIHH", b, 0)
        if machine != 0x01F2 or symtab == 0:
            continue   # e.g. an anonymous (LTCG) object: nothing to read
        strtab = symtab + 18 * nsym
        index = {}
        i = 0
        while i < nsym:
            raw = b[symtab + 18 * i:symtab + 18 * i + 18]
            if raw[:4] == b"\0\0\0\0":
                off = struct.unpack_from("<I", raw, 4)[0]
                end = b.index(b"\0", strtab + off)
                name = b[strtab + off:end].decode("latin-1")
            else:
                name = raw[:8].rstrip(b"\0").decode("latin-1")
            if name in wanted:
                index[i] = name
            i += 1 + raw[17]
        if not index:
            continue
        for s in range(nsec):
            h = 20 + opt + 40 * s
            relptr, _, nrel = struct.unpack_from("<IIH", b, h + 24)
            for r in range(nrel):
                _, sym, kind = struct.unpack_from("<IIH", b, relptr + 10 * r)
                if kind != 0x12 and sym in index:
                    found.setdefault(index[sym], set()).add(kind)
    return found


def defined_externals(paths):
    """External symbols the objects define (any section, COMDAT or not)."""
    out = set()
    for path in paths:
        b = open(path, "rb").read()
        if len(b) < 20:
            continue
        machine, nsec, _, symtab, nsym, opt, _ = struct.unpack_from("<HHIIIHH", b, 0)
        if machine != 0x01F2 or symtab == 0:
            continue
        strtab = symtab + 18 * nsym
        i = 0
        while i < nsym:
            raw = b[symtab + 18 * i:symtab + 18 * i + 18]
            section, storage = struct.unpack_from("<h", raw, 12)[0], raw[16]
            if storage == 2 and section > 0:
                if raw[:4] == b"\0\0\0\0":
                    off = struct.unpack_from("<I", raw, 4)[0]
                    out.add(b[strtab + off:b.index(b"\0", strtab + off)].decode("latin-1"))
                else:
                    out.add(raw[:8].rstrip(b"\0").decode("latin-1"))
            i += 1 + raw[17]
    return out


def initialized_externals(paths):
    """External symbols the objects define in a section that has content (not .bss, not code)."""
    out = set()
    for path in paths:
        b = open(path, "rb").read()
        if len(b) < 20:
            continue
        machine, nsec, _, symtab, nsym, opt, _ = struct.unpack_from("<HHIIIHH", b, 0)
        if machine != 0x01F2 or symtab == 0:
            continue
        flags = [struct.unpack_from("<I", b, 20 + opt + 40 * k + 36)[0] for k in range(nsec)]
        strtab = symtab + 18 * nsym
        i = 0
        while i < nsym:
            raw = b[symtab + 18 * i:symtab + 18 * i + 18]
            section, storage = struct.unpack_from("<h", raw, 12)[0], raw[16]
            if storage == 2 and 0 < section <= nsec and not flags[section - 1] & 0x80 and not flags[section - 1] & 0x20:
                if raw[:4] == b"\0\0\0\0":
                    off = struct.unpack_from("<I", raw, 4)[0]
                    out.add(b[strtab + off:b.index(b"\0", strtab + off)].decode("latin-1"))
                else:
                    out.add(raw[:8].rstrip(b"\0").decode("latin-1"))
            i += 1 + raw[17]
    return out


def library_symbols(path):
    """Public symbols of a .lib, from its first linker member."""
    b = open(path, "rb").read()
    if b[:8] != b"!<arch>\n":
        return set()
    size = int(b[8 + 48:8 + 58].decode().strip())
    body = b[8 + 60:8 + 60 + size]
    count = struct.unpack_from(">I", body, 0)[0]
    names = body[4 + 4 * count:].split(b"\0")
    return {n.decode("latin-1") for n in names[:count] if n}
