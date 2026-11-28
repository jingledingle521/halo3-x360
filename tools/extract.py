"""Copy the disc's files out of an ISO into a folder (for an emulator or a loose-file install).
  extract.py <iso> <out dir> [regex]     skips $SystemUpdate and files already there with the same size
"""
import os, re, struct, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import xiso


def walk(f, base, sector, size, out, only, rel=""):
    os.makedirs(out, exist_ok=True)
    for name, start, fsize, is_dir in xiso.read_dir(f, base, sector, size):
        if name.lower() == "$systemupdate":
            continue
        dst = os.path.join(out, name)
        if is_dir:
            walk(f, base, start, fsize, dst, only, rel + name + "/")
        elif only and not only.search(rel + name):
            continue
        elif os.path.isfile(dst) and os.path.getsize(dst) == fsize:
            continue
        else:
            f.seek(base + start * xiso.SECTOR)
            with open(dst, "wb") as o:
                left = fsize
                while left:
                    d = f.read(min(left, 8 << 20))
                    if not d:
                        raise SystemExit("short read")
                    o.write(d)
                    left -= len(d)
            print("wrote %s (%d bytes)" % (rel + name, fsize), flush=True)


def main():
    only = re.compile(sys.argv[3], re.I) if len(sys.argv) > 3 else None
    with open(sys.argv[1], "rb") as f:
        base = xiso.find_base(f)
        f.seek(base + 0x10000 + 20)
        sector, size = struct.unpack("<II", f.read(8))
        walk(f, base, sector, size, sys.argv[2], only)


if __name__ == "__main__":
    main()
