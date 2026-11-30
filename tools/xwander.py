"""Wander a map in the patched Xenia (tools/xctl.py's remote control), on foot or in a vehicle, to catch the physics
freeze: legs of driving with random steering; when a leg leaves the view almost unchanged (blocked), reverse and turn;
when reversing does not change it either, it is the freeze, not a wall: say so, keep frames and stop.

  xwander.py <minutes> [log]   log: Xenia's xenia.log, whose "x360: STUCK" lines (src/x360_host.cpp) are echoed
"""
import os
import random
import sys
import time

from PIL import Image, ImageChops

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import xctl

OUT = os.path.join(xctl.SHOTS, "wander")


def frame(x, name):
    path = x.see("wander/" + name)
    return Image.open(path).convert("L").resize((192, 108))


def change(a, b):
    d = ImageChops.difference(a, b)
    return sum(d.getdata()) / (192 * 108)


def stuck_lines(log, seen):
    if not log or not os.path.exists(log):
        return []
    with open(log, "rb") as f:
        f.seek(seen[0])
        data = f.read()
        seen[0] = f.tell()
    return [l.split("string=")[-1].strip() for l in data.decode("latin-1").splitlines() if "x360: STUCK" in l or "x360: unstuck" in l]


def main():
    minutes = float(sys.argv[1])
    log = sys.argv[2] if len(sys.argv) > 2 else None
    os.makedirs(OUT, exist_ok=True)
    seen = [os.path.getsize(log) if log and os.path.exists(log) else 0]
    x = xctl.Xctl()
    end = time.time() + minutes * 60
    leg = 0
    last = frame(x, "start")
    while time.time() < end:
        leg += 1
        steer = random.uniform(-0.6, 0.6)
        x.walk(2000, steer)
        now = frame(x, "leg")
        c = change(last, now)
        for l in stuck_lines(log, seen):
            print("   log:", l, flush=True)
        if c < 4.0:
            # blocked: back off and turn
            x.pad(ly=-32767, rx=32767 if random.random() < 0.5 else -32767)
            time.sleep(1.5)
            x.pad()
            after = frame(x, "backoff")
            c2 = change(now, after)
            print("leg %d: blocked (change %.1f), backed off (change %.1f)" % (leg, c, c2), flush=True)
            if c2 < 2.0:
                frame(x, "freeze_%d" % leg)
                # where every guest thread is, twice: the ones that do not move are where it is stuck
                with open(os.path.join(OUT, "freeze_%d_stacks.txt" % leg), "w") as f:
                    for sample in range(2):
                        f.write("sample %d\n" % sample)
                        f.write(x.cmd("stacks").replace(";", "\n") + "\n")
                        time.sleep(2)
                print("stacks: %s" % os.path.join(OUT, "freeze_%d_stacks.txt" % leg), flush=True)
                for l in stuck_lines(log, seen):
                    print("   log:", l, flush=True)
                print("FREEZE? leg %d: nothing moved while driving or reversing" % leg, flush=True)
                x.release()
                return
            now = after
        last = now
    x.release()
    print("wandered %d legs, no freeze" % leg)


if __name__ == "__main__":
    main()
