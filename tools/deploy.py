"""Put the game on a console over XBDM.
  deploy.py <host> <remote dir> disc <iso> [regex]   copy the disc's files (skips $SystemUpdate and files already there
                                                     with the same size); with a regex, only paths matching it
  deploy.py <host> <remote dir> xex [<local xex> [<remote name>]]   copy the built executable (default build/out/default.xex -> halo3_x360.xex)
"""
import os, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import xbdm, xiso

SKIP = {"$systemupdate"}


def remote_sizes(x, d):
    code, text, lines = x.cmd('dirlist name="%s"' % d)
    out = {}
    for l in lines:
        name = l.split('name="', 1)[1].split('"', 1)[0]
        lo = int(l.split("sizelo=", 1)[1].split()[0], 16)
        hi = int(l.split("sizehi=", 1)[1].split()[0], 16)
        out[name.lower()] = None if " directory" in l else (hi << 32) | lo
    return code, out


def send_stream(x, f, size, remote):
    x.send('sendfile name="%s" length=0x%x' % (remote, size))
    l = x.line()
    if not l.startswith("204"):
        raise IOError("sendfile %s: %s" % (remote, l))
    left = size
    while left:
        d = f.read(min(left, 4 << 20))
        if not d:
            raise IOError("short read")
        x.s.sendall(d)
        left -= len(d)
    l = x.line()
    if not l.startswith("200"):
        raise IOError("sendfile %s: %s" % (remote, l))


def walk(x, f, base, sector, size, remote, only=None, rel=''):
    code, have = remote_sizes(x, remote)
    if code != 202:
        print("mkdir", remote, *x.cmd('mkdir name="%s"' % remote)[:2], flush=True)
        have = {}
    for name, start, fsize, is_dir in xiso.read_dir(f, base, sector, size):
        if name.lower() in SKIP:
            continue
        r = remote + "\\" + name
        if is_dir:
            walk(x, f, base, start, fsize, r, only, rel + name + '/')
        elif only and not only.search(rel + name):
            pass
        elif have.get(name.lower()) == fsize:
            print("have  %s" % r, flush=True)
        else:
            t = time.time()
            f.seek(base + start * xiso.SECTOR)
            send_stream(x, f, fsize, r)
            dt = max(time.time() - t, 1e-3)
            print("sent  %s %d bytes %.1f MB/s" % (r, fsize, fsize / dt / 1e6), flush=True)


def main():
    host, remote, what = sys.argv[1], sys.argv[2].rstrip("\\"), sys.argv[3]
    x = xbdm.Xbdm(host, timeout=120)
    if what == "disc":
        import struct
        with open(sys.argv[4], "rb") as f:
            base = xiso.find_base(f)
            f.seek(base + 0x10000 + 20)
            sector, size = struct.unpack("<II", f.read(8))
            import re
            only = re.compile(sys.argv[5], re.I) if len(sys.argv) > 5 else None
            walk(x, f, base, sector, size, remote, only)
    else:
        root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
        local = sys.argv[4] if len(sys.argv) > 4 else os.path.join(root, "build", "out", "default.xex")
        name = sys.argv[5] if len(sys.argv) > 5 else "halo3_x360.xex"
        with open(local, "rb") as f:
            send_stream(x, f, os.path.getsize(local), remote + "\\" + name)
        print("sent  %s\%s" % (remote, name))
    x.close()


if __name__ == "__main__":
    main()
