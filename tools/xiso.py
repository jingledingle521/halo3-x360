"""Read files out of an Xbox / Xbox 360 disc image (XDVDFS).
  xiso.py ls  <iso>
  xiso.py get <iso> <path inside the disc> <output file>
"""
import struct
import sys

SECTOR = 2048
MAGIC = b"MICROSOFT*XBOX*MEDIA"
OFFSETS = (0, 0x0FD90000, 0x02080000, 0x18300000, 0x04100000)


def find_base(f):
    for base in OFFSETS:
        f.seek(base + 0x10000)
        if f.read(20) == MAGIC:
            return base
    raise SystemExit("no XDVDFS volume found")


def read_dir(f, base, sector, size):
    if size == 0:
        return []
    f.seek(base + sector * SECTOR)
    table = f.read(size)
    out, stack, seen = [], [0], set()
    while stack:
        off = stack.pop()
        if off in seen or off + 14 > len(table):
            continue
        seen.add(off)
        left, right, start, fsize, attr, nlen = struct.unpack_from("<HHIIBB", table, off)
        if left == 0xFFFF:
            continue
        out.append((table[off + 14:off + 14 + nlen].decode("latin-1"), start, fsize, bool(attr & 0x10)))
        if left:
            stack.append(left * 4)
        if right:
            stack.append(right * 4)
    return sorted(out)


def main():
    cmd, iso = sys.argv[1], sys.argv[2]
    with open(iso, "rb") as f:
        base = find_base(f)
        f.seek(base + 0x10000 + 20)
        sector, size = struct.unpack("<II", f.read(8))
        if cmd == "ls":
            print("volume at 0x%X" % base)
            for name, start, fsize, is_dir in read_dir(f, base, sector, size):
                print("%-28s %s %d" % (name, "DIR " if is_dir else "file", fsize))
            return
        parts = [p for p in sys.argv[3].replace("\\", "/").split("/") if p]
        for i, part in enumerate(parts):
            for name, start, fsize, is_dir in read_dir(f, base, sector, size):
                if name.lower() == part.lower():
                    break
            else:
                raise SystemExit("not found: " + part)
            if i < len(parts) - 1:
                sector, size = start, fsize
        f.seek(base + start * SECTOR)
        with open(sys.argv[4], "wb") as o:
            left = fsize
            while left:
                chunk = f.read(min(left, 8 << 20))
                if not chunk:
                    raise SystemExit("short read")
                o.write(chunk)
                left -= len(chunk)
        print("wrote %s (%d bytes)" % (sys.argv[4], fsize))


if __name__ == "__main__":
    main()
