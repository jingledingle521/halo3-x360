"""Drive a game running in the patched Xenia (E:/Emulators/XeniaDev, --remote_control_port) from here, closed-loop:
act, look at the frame, decide. Works the same for retail and for this build.

  xctl.py ping
  xctl.py see [name]                       save the current frame as build/run/xctl/<name>.png (default: now.png)
  xctl.py tap <button>[+<button>...] [ms]  press and release (A B X Y LB RB START BACK UP DOWN LEFT RIGHT LS RS)
  xctl.py hold <what> <ms>                 hold for ms: forward back left right (left stick), lookleft lookright
                                           lookup lookdown (right stick), lt rt, or a button name
  xctl.py walk <ms> [turn]                 forward for ms, steering with the right stick (-1..1, negative = left)
  xctl.py release                          let go of everything
  xctl.py read <address hex> <length>      guest memory, hex
Port: XCTL_PORT (default 7766).
"""
import os
import socket
import sys
import time

PORT = int(os.environ.get("XCTL_PORT", "7766"))
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SHOTS = os.path.join(ROOT, "build", "run", "xctl")
BUTTONS = {"UP": 0x0001, "DOWN": 0x0002, "LEFT": 0x0004, "RIGHT": 0x0008, "START": 0x0010, "BACK": 0x0020,
           "LS": 0x0040, "RS": 0x0080, "LB": 0x0100, "RB": 0x0200, "A": 0x1000, "B": 0x2000, "X": 0x4000, "Y": 0x8000}
STICKS = {"forward": (0, 32767, 0, 0), "back": (0, -32767, 0, 0), "left": (-32767, 0, 0, 0), "right": (32767, 0, 0, 0),
          "lookleft": (0, 0, -32767, 0), "lookright": (0, 0, 32767, 0), "lookup": (0, 0, 0, 32767),
          "lookdown": (0, 0, 0, -32767)}


class Xctl:
    def __init__(self, port=PORT, timeout=30.0):
        self.s = socket.create_connection(("127.0.0.1", port), timeout=timeout)
        self.buf = b""

    def cmd(self, line):
        self.s.sendall(line.encode() + b"\n")
        while b"\n" not in self.buf:
            data = self.s.recv(65536)
            if not data:
                raise IOError("connection closed")
            self.buf += data
        reply, self.buf = self.buf.split(b"\n", 1)
        return reply.decode()

    def pad(self, buttons=0, lt=0, rt=0, lx=0, ly=0, rx=0, ry=0):
        return self.cmd("pad %x %d %d %d %d %d %d" % (buttons, lt, rt, lx, ly, rx, ry))

    def release(self):
        return self.cmd("release")

    def tap(self, buttons, ms=150):
        return self.cmd("tap %x %d" % (buttons, ms))

    def see(self, name="now"):
        os.makedirs(SHOTS, exist_ok=True)
        path = os.path.join(SHOTS, name + ".png")
        reply = self.cmd("shot " + path)
        return path if reply == "ok" else reply

    def hold(self, what, ms):
        if what in STICKS:
            lx, ly, rx, ry = STICKS[what]
            self.pad(lx=lx, ly=ly, rx=rx, ry=ry)
        elif what in ("lt", "rt"):
            self.pad(lt=255 if what == "lt" else 0, rt=255 if what == "rt" else 0)
        else:
            self.pad(buttons=buttons_of(what))
        time.sleep(ms / 1000.0)
        self.pad()

    def walk(self, ms, turn=0.0):
        self.pad(ly=32767, rx=int(max(-1.0, min(1.0, turn)) * 32767))
        time.sleep(ms / 1000.0)
        self.pad()

    def read(self, address, length):
        return bytes.fromhex(self.cmd("read %x %d" % (address, length)))


def buttons_of(text):
    value = 0
    for name in text.upper().split("+"):
        value |= BUTTONS[name]
    return value


def main():
    a = sys.argv[1:]
    x = Xctl()
    if a[0] == "ping":
        print(x.cmd("ping"))
    elif a[0] == "see":
        print(x.see(a[1] if len(a) > 1 else "now"))
    elif a[0] == "tap":
        print(x.tap(buttons_of(a[1]), int(a[2]) if len(a) > 2 else 150))
    elif a[0] == "hold":
        x.hold(a[1], int(a[2]))
        print("ok")
    elif a[0] == "walk":
        x.walk(int(a[1]), float(a[2]) if len(a) > 2 else 0.0)
        print("ok")
    elif a[0] == "release":
        print(x.release())
    elif a[0] == "read":
        print(x.read(int(a[1], 16), int(a[2])).hex())
    else:
        raise SystemExit(__doc__)


if __name__ == "__main__":
    main()
