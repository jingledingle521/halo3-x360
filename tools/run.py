"""Launch a title on a console over XBDM, record its debug output, and report where it stops.
  run.py <host> <remote xex> [--seconds N] [--map build/link/pass2.map] [--log build/run/last.log] [--stay] [--attach]
The title is started under the debugger, so an exception or a stub's breakpoint stops it; the registers and a
symbolized call chain are then written to the log. Unless --stay is given the console is returned to its dashboard.
"""
import bisect, os, re, socket, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import xbdm

STOPS = ("exception", "break", "assert", "rip", "singlestep", "data")


def load_map(path):
    syms = []
    if not path or not os.path.exists(path):
        return syms
    pat = re.compile(r"^\s*[0-9a-fA-F]{4}:[0-9a-fA-F]{8}\s+(\S+)\s+([0-9a-fA-F]{8})\s+(?:f\s+)?(?:i\s+)?(\S+)")
    for line in open(path, encoding="latin-1"):
        m = pat.match(line)
        if m:
            syms.append((int(m.group(2), 16), m.group(1), m.group(3)))
    syms.sort()
    return syms


def symbolize(syms, addr):
    if not syms:
        return ""
    i = bisect.bisect_right(syms, (addr, "\xff", "")) - 1
    if i < 0:
        return ""
    a, name, obj = syms[i]
    if addr - a > 0x40000:
        return ""
    return "%s+0x%x (%s)" % (name, addr - a, obj)


def connect(host, tries=120):
    last = None
    for _ in range(tries):
        try:
            return xbdm.Xbdm(host, timeout=5)
        except OSError as e:
            last = e
            time.sleep(0.5)
    raise last


def wait_port(host, port, seconds):
    end = time.time() + seconds
    while time.time() < end:
        try:
            socket.create_connection((host, port), timeout=2).close()
            return True
        except OSError:
            time.sleep(2)
    return False


def getmem(x, addr, n):
    code, text, lines = x.cmd("getmem addr=0x%08x length=0x%x" % (addr, n))
    hexs = "".join(lines)
    out = bytearray()
    for i in range(0, len(hexs) - 1, 2):
        try:
            out.append(int(hexs[i:i + 2], 16))
        except ValueError:
            return None
    return bytes(out) if len(out) == n else None


def rd32(x, addr):
    d = getmem(x, addr, 4)
    return int.from_bytes(d, "big") if d else None


def cstring(x, addr, limit=200):
    d = getmem(x, addr, limit)
    if not d:
        return None
    return d.split(b"\0", 1)[0].decode("latin-1")


def report(c, syms, out, stopped):
    m = re.search(r"thread=(0x[0-9a-fA-F]+|\d+)", stopped)
    tid = int(m.group(1), 0) if m else None
    if tid is not None:
        code, text, lines = c.cmd("getcontext thread=0x%x control int" % tid)
        out("context: %d %s" % (code, text))
        regs = {}
        for l in lines:
            out("  " + l)
            for k, v in re.findall(r"(\w+)=0[xq]([0-9a-fA-F]+)", l):
                regs[k.lower()] = int(v, 16) & 0xFFFFFFFF
        iar, lr, sp = regs.get("iar"), regs.get("lr"), regs.get("gpr1")
        if iar is not None: out("pc  %08x %s" % (iar, symbolize(syms, iar)))
        if lr is not None: out("lr  %08x %s" % (lr, symbolize(syms, lr)))
        r3 = regs.get("gpr3")
        for name in ("x360_last_stub",):
            for a, nm, obj in syms:
                if nm.endswith(name) or name in nm and "last_stub" in nm:
                    p = rd32(c, a)
                    if p:
                        out("last stub: %s" % cstring(c, p))
                    break
        depth = 0
        while sp and depth < 40:
            nxt = rd32(c, sp)
            if not nxt or nxt <= sp:
                break
            ret = rd32(c, nxt - 8)
            if ret is not None:
                out("  frame %08x ret %08x %s" % (nxt, ret, symbolize(syms, ret)))
            sp = nxt
            depth += 1


def main():
    args = sys.argv[1:]
    host, title = args[0], args[1]
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    seconds, stay, attach, nogo = 60.0, False, False, False
    mapf = os.path.join(root, "build", "link", "pass2.map")
    logf = os.path.join(root, "build", "run", "last.log")
    i = 2
    while i < len(args):
        if args[i] == "--seconds": seconds = float(args[i + 1]); i += 2
        elif args[i] == "--map": mapf = args[i + 1]; i += 2
        elif args[i] == "--log": logf = args[i + 1]; i += 2
        elif args[i] == "--stay": stay = True; i += 1
        elif args[i] == "--attach": attach = True; i += 1
        elif args[i] == "--where": attach = nogo = True; i += 1
        else: raise SystemExit("unknown option " + args[i])
    os.makedirs(os.path.dirname(logf), exist_ok=True)
    syms = load_map(mapf)
    log = open(logf, "w", encoding="utf-8", newline="\n")
    t0 = time.time()

    def out(s):
        s = "%7.2f %s" % (time.time() - t0, s)
        print(s, flush=True)
        log.write(s + "\n"); log.flush()

    if not attach:
        d = title.rsplit("\\", 1)[0]
        leaf = title.rsplit("\\", 1)[1].lower()
        loaded = False
        for attempt in range(3):
            x = connect(host)
            # the console restarts its network while it switches title, so the reply does not always arrive
            # (no `debug` flag: on this console's xbdm that route goes through a helper and falls back to the dashboard)
            try:
                out("launch: %s %s" % x.cmd('magicboot title="%s" directory="%s"' % (title, d))[:2])
            except (EOFError, OSError):
                out("launch: sent (no reply; the console is switching title)")
            try: x.s.close()
            except OSError: pass
            end = time.time() + 25
            while time.time() < end and not loaded:
                try:
                    x = xbdm.Xbdm(host, timeout=2)
                    loaded = any(leaf in l.lower() for l in x.cmd("modules")[2])
                    x.s.close()
                except (EOFError, OSError):
                    pass
                if not loaded:
                    time.sleep(0.2)
            if loaded:
                break
            # Launching over a title that is stopped at a crash makes the console restart into the dashboard instead.
            out("title not loaded; waiting for the dashboard (its FTP server) and launching again")
            wait_port(host, 21, 180)
            time.sleep(3)
        out("title module loaded" if loaded else "title module not seen after 3 launches")
        if not loaded:
            raise SystemExit(1)
    c = connect(host)
    out("debugger: %s %s" % c.cmd('debugger connect override name="halo3-x360"')[:2])
    n = connect(host)
    n.send("notify reconnectport=0x2dc6 reverse")
    out("notify: " + n.line())
    out("stopon: %s %s" % c.cmd("stopon fce")[:2])
    if nogo:
        tid = None
        for l in c.cmd("threads")[2]:
            t = int(l) & 0xFFFFFFFF
            r = c.cmd("isstopped thread=0x%x" % t)
            if r[0] == 200 and ("exception" in r[1] or "break" in r[1]):
                out("stopped: thread=0x%x %s" % (t, r[1]))
                report(c, syms, out, "thread=0x%x" % t)
        return
    out("go: %s %s" % c.cmd("go")[:2])

    n.s.settimeout(1.0)
    stopped = None
    end = time.time() + seconds
    while time.time() < end and not stopped:
        try:
            l = n.line()
        except socket.timeout:
            continue
        except (EOFError, OSError) as e:
            out("notification channel closed: %r" % (e,))
            break
        out("| " + l)
        w = l.split(" ", 1)[0]
        if w in STOPS:
            stopped = l
        elif w == "execution" and "pending" in l:
            c.cmd("go")
    if stopped:
        report(c, syms, out, stopped)
        code, text, lines = c.cmd("threads")
        out("threads: " + " ".join(lines))
    else:
        out("no stop within %.0f seconds" % seconds)
        code, text, lines = c.cmd("xbeinfo running")
        out("running: " + " ".join(lines))
    if not stay:
        try:
            out("reboot to dashboard: %s %s" % c.cmd("magicboot")[:2])
        except (EOFError, OSError):
            out("rebooting")
    log.close()


if __name__ == "__main__":
    main()
