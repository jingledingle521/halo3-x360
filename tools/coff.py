"""Minimal writer for Xbox 360 COFF objects (machine PPCBE): little-endian COFF structures, big-endian section data.

    obj = Coff()
    s = obj.section(".data", DATA_FLAGS, data_bytes)
    obj.define("name", s, offset)                      # external symbol in a section
    s.reloc(offset, "target", ADDR32)                  # addend is the big-endian word already at `offset`
    s.reloc_hi(offset, "target", disp); s.reloc_lo(offset, "target", disp)   # lis / addi-style pairs
    obj.write(path)
"""
import struct

MACHINE_PPCBE = 0x01F2
ADDR32, REL24, REFHI, REFLO, PAIR = 0x0002, 0x0006, 0x0010, 0x0011, 0x0012

ALIGN = {1: 0x00100000, 2: 0x00200000, 4: 0x00300000, 8: 0x00400000, 16: 0x00500000, 32: 0x00600000, 64: 0x00700000,
         128: 0x00800000, 256: 0x00900000, 512: 0x00A00000, 1024: 0x00B00000, 2048: 0x00C00000, 4096: 0x00D00000}
DATA_FLAGS = 0xC0000040   # initialized data, read, write
RDATA_FLAGS = 0x40000040  # initialized data, read
BSS_FLAGS = 0xC0000080    # uninitialized data, read, write
TEXT_FLAGS = 0x60000020   # code, execute, read
DRECTVE_FLAGS = 0x00100A00


class Section:
    def __init__(self, name, flags, data, size=None, align=4):
        self.name, self.flags, self.data, self.align = name, flags | ALIGN[align], data, align
        self.size = len(data) if size is None else size
        self.relocs = []  # (offset, symbol name or None, type, raw symbol-index value for PAIR)

    def reloc(self, offset, symbol, kind):
        self.relocs.append((offset, symbol, kind, 0))

    def reloc_hi(self, offset, symbol, disp=0):
        """`offset` is the instruction's address; its 16-bit immediate gets the adjusted high half of symbol+disp."""
        self.relocs.append((offset, symbol, REFHI, 0))
        self.relocs.append((offset, None, PAIR, disp & 0xFFFFFFFF))

    def reloc_lo(self, offset, symbol, disp=0):
        self.relocs.append((offset, symbol, REFLO, 0))
        self.relocs.append((offset, None, PAIR, disp & 0xFFFFFFFF))


class Coff:
    def __init__(self):
        self.sections = []
        self.symbols = []     # (name, value, section number, type, storage class)
        self.index = {}

    def section(self, name, flags, data=b"", size=None, align=4):
        s = Section(name, flags, data, size, align)
        self.sections.append(s)
        s.number = len(self.sections)
        return s

    def define(self, name, section, value=0, function=False, external=True):
        if name in self.index:
            sym = self.symbols[self.index[name]]
            if sym[2] != 0:
                raise ValueError("symbol defined twice: " + name)
            self.symbols[self.index[name]] = (name, value, section.number, 0x20 if function else 0, 2 if external else 3)
            return
        self.index[name] = len(self.symbols)
        self.symbols.append((name, value, section.number, 0x20 if function else 0, 2 if external else 3))

    def extern(self, name):
        if name not in self.index:
            self.index[name] = len(self.symbols)
            self.symbols.append((name, 0, 0, 0, 2))
        return self.index[name]

    def directive(self, text):
        for s in self.sections:
            if s.name == ".drectve":
                s.data += text.encode("latin-1") + b" "
                s.size = len(s.data)
                return
        self.section(".drectve", 0, text.encode("latin-1") + b" ", align=1).flags = DRECTVE_FLAGS

    def write(self, path):
        for s in self.sections:
            for _, symbol, _, _ in s.relocs:
                if symbol is not None:
                    self.extern(symbol)
        strings = bytearray()

        def name_field(name):
            raw = name.encode("latin-1")
            if len(raw) <= 8:
                return raw.ljust(8, b"\0")
            off = 4 + len(strings)
            strings.extend(raw + b"\0")
            return struct.pack("<II", 0, off)

        pos = 20 + 40 * len(self.sections)
        layout = []
        for s in self.sections:
            raw = 0 if s.flags & 0x80 else pos
            if raw:
                pos += len(s.data)
            rel = pos if s.relocs else 0
            # more than 0xFFFF relocations: IMAGE_SCN_LNK_NRELOC_OVFL, the real count in an extra first entry
            pos += 10 * (len(s.relocs) + (1 if len(s.relocs) >= 0xFFFF else 0))
            layout.append((raw, rel))
        symtab = pos
        out = bytearray(struct.pack("<HHIIIHH", MACHINE_PPCBE, len(self.sections), 0, symtab, len(self.symbols), 0, 0x0180))
        section_names = []
        for s in self.sections:
            raw = s.name.encode("latin-1")
            if len(raw) > 8:
                off = 4 + len(strings)
                strings.extend(raw + b"\0")
                raw = ("/%d" % off).encode()
            section_names.append(raw.ljust(8, b"\0"))
        for s, (raw, rel), nm in zip(self.sections, layout, section_names):
            many = len(s.relocs) >= 0xFFFF
            out += nm + struct.pack("<IIIIIIHHI", 0, 0, s.size, raw, rel, 0, 0xFFFF if many else len(s.relocs), 0,
                                    s.flags | (0x01000000 if many else 0))
        for s, (raw, rel) in zip(self.sections, layout):
            if raw:
                out += s.data
            if len(s.relocs) >= 0xFFFF:
                out += struct.pack("<IIH", len(s.relocs) + 1, 0, 0)
            for offset, symbol, kind, value in s.relocs:
                out += struct.pack("<IIH", offset, value if symbol is None else self.index[symbol], kind)
        assert len(out) == symtab
        for name, value, number, kind, storage in self.symbols:
            out += name_field(name) + struct.pack("<IhHBB", value, number, kind, storage, 0)
        out += struct.pack("<I", 4 + len(strings)) + strings
        with open(path, "wb") as f:
            f.write(out)
