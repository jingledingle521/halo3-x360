"""Minimal XBDM client (the debug monitor on port 730 of a console running xbdm).
  xbdm.py <host> cmd "<command>"          send one command, print the reply
  xbdm.py <host> ls <console path>        directory listing
  xbdm.py <host> put <local> <remote>     send a file
  xbdm.py <host> get <remote> <local>     fetch a file
  xbdm.py <host> mkdir <remote>
  xbdm.py <host> run <remote xex> [seconds]   launch a title and print debug output for a while
"""
import socket, struct, sys, os, time

PORT = 730


class Xbdm:
    def __init__(self, host, timeout=10.0):
        self.s = socket.create_connection((host, PORT), timeout=timeout)
        self.buf = b""
        self.line()  # 201- connected

    def _fill(self):
        d = self.s.recv(65536)
        if not d:
            raise EOFError("connection closed")
        self.buf += d

    def line(self):
        while b"\r\n" not in self.buf:
            self._fill()
        l, self.buf = self.buf.split(b"\r\n", 1)
        return l.decode("latin-1")

    def raw(self, n):
        while len(self.buf) < n:
            self._fill()
        d, self.buf = self.buf[:n], self.buf[n:]
        return d

    def send(self, cmd):
        self.s.sendall(cmd.encode("latin-1") + b"\r\n")

    def cmd(self, cmd):
        """Returns (code, text, lines). Multi-line replies (202) are read to the terminating '.'."""
        self.send(cmd)
        l = self.line()
        code = int(l[:3])
        lines = []
        if code == 202:
            while True:
                x = self.line()
                if x == ".":
                    break
                lines.append(x)
        return code, l[5:], lines

    def put(self, local, remote):
        size = os.path.getsize(local)
        self.send('sendfile name="%s" length=0x%x' % (remote, size))
        l = self.line()
        if not l.startswith("204"):
            raise IOError("sendfile %s: %s" % (remote, l))
        with open(local, "rb") as f:
            while True:
                d = f.read(1 << 20)
                if not d:
                    break
                self.s.sendall(d)
        l = self.line()
        if not l.startswith("200"):
            raise IOError("sendfile %s: %s" % (remote, l))
        return size

    def get(self, remote, local):
        self.send('getfile name="%s"' % remote)
        l = self.line()
        if not l.startswith("203"):
            raise IOError("getfile %s: %s" % (remote, l))
        size = struct.unpack("<I", self.raw(4))[0]
        with open(local, "wb") as f:
            left = size
            while left:
                n = min(left, 1 << 20)
                if len(self.buf) < n and len(self.buf) > 0:
                    n = len(self.buf)
                f.write(self.raw(n))
                left -= n
        return size

    def close(self):
        try:
            self.send("bye")
        except OSError:
            pass
        self.s.close()


def main():
    host, op = sys.argv[1], sys.argv[2]
    x = Xbdm(host)
    if op == "cmd":
        code, text, lines = x.cmd(sys.argv[3])
        print(code, text)
        for l in lines:
            print(l)
    elif op == "ls":
        code, text, lines = x.cmd('dirlist name="%s"' % sys.argv[3])
        print(code, text)
        for l in lines:
            print(l)
    elif op == "mkdir":
        print(*x.cmd('mkdir name="%s"' % sys.argv[3])[:2])
    elif op == "put":
        t = time.time()
        n = x.put(sys.argv[3], sys.argv[4])
        print("sent %d bytes in %.1fs" % (n, time.time() - t))
    elif op == "get":
        n = x.get(sys.argv[3], sys.argv[4])
        print("got %d bytes" % n)
    elif op == "run":
        path = sys.argv[3]
        secs = float(sys.argv[4]) if len(sys.argv) > 4 else 30
        d = path.rsplit("\\", 1)[0]
        print(*x.cmd('magicboot title="%s" directory="%s"' % (path, d))[:2])
    x.close()


if __name__ == "__main__":
    main()
