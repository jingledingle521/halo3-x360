"""Show where every thread of the running title is.   sample.py <host> [map]
Stops the title, prints each thread's program counter and call chain with names from the link map, and resumes it."""
import os, re, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import xbdm, run

host = sys.argv[1]
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
syms = run.load_map(sys.argv[2] if len(sys.argv) > 2 else os.path.join(root, "build", "link", "pass2.map"))
c = xbdm.Xbdm(host)
print("stop:", *c.cmd("stop")[:2])
for l in c.cmd("threads")[2]:
    t = int(l) & 0xFFFFFFFF
    regs = {}
    for x in c.cmd("getcontext thread=0x%x control int" % t)[2]:
        for k, v in re.findall(r"(\w+)=0[xq]([0-9a-fA-F]+)", x):
            regs[k.lower()] = int(v, 16) & 0xFFFFFFFF
    iar, sp = regs.get("iar", 0), regs.get("gpr1", 0)
    chain = []
    depth = 0
    while sp and depth < 48:
        nxt = run.rd32(c, sp)
        if not nxt or nxt <= sp:
            break
        ret = run.rd32(c, nxt - 8)
        if ret and 0x82000000 <= ret < 0x84000000:
            chain.append(run.symbolize(syms, ret).split(" (")[0])
        sp = nxt
        depth += 1
    if 0x82000000 <= iar < 0x84000000 or chain:
        print("thread %08x pc %08x %s" % (t, iar, run.symbolize(syms, iar)))
        for f in chain:
            print("      <- " + f)
print("go:", *c.cmd("go")[:2])
c.close()
