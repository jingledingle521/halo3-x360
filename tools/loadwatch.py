"""Launch a title with the debugger and the notification channel attached before the launch, so that what happens
while the image loads is recorded too (run.py attaches once the module is listed, which is too late for a failure
during loading).
  loadwatch.py <host> <remote xex> [seconds] [log]
"""
import os, socket, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import xbdm, run


def main():
    host, title = sys.argv[1], sys.argv[2]
    seconds = float(sys.argv[3]) if len(sys.argv) > 3 else 60
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    logf = sys.argv[4] if len(sys.argv) > 4 else os.path.join(root, "build", "run", "load.log")
    os.makedirs(os.path.dirname(logf), exist_ok=True)
    syms = run.load_map(os.path.join(root, "build", "link", "pass2.map"))
    log = open(logf, "w", encoding="utf-8", newline="\n")
    t0 = time.time()

    def out(s):
        s = "%7.2f %s" % (time.time() - t0, s)
        print(s, flush=True)
        log.write(s + "\n"); log.flush()

    run.wait_port(host, 21, 300)
    time.sleep(2)
    c = run.connect(host)
    out("debugger: %s %s" % c.cmd('debugger connect override name="halo3-x360"')[:2])
    n = run.connect(host)
    n.send("notify reconnectport=0x2dc6 reverse")
    out("notify: " + n.line())
    out("stopon: %s %s" % c.cmd("stopon fce")[:2])
    x = run.connect(host)
    d = title.rsplit("\\", 1)[0]
    try:
        out("launch: %s %s" % x.cmd('magicboot title="%s" directory="%s"' % (title, d))[:2])
    except (EOFError, OSError):
        out("launch: sent")
    n.s.settimeout(1.0)
    end = time.time() + seconds
    quiet = 0
    misaligned = {}
    while time.time() < end:
        try:
            l = n.line()
            quiet = 0
        except socket.timeout:
            quiet += 1
            continue
        except (EOFError, OSError) as e:
            out("notification channel closed: %r; reconnecting" % (e,))
            try:
                n = run.connect(host, tries=40)
                n.send("notify reconnectport=0x2dc6 reverse")
                out("notify: " + n.line())
                n.s.settimeout(1.0)
                c = run.connect(host)
                c.cmd('debugger connect override name="halo3-x360"')
            except OSError as e2:
                out("console not reachable: %r" % (e2,))
                break
            continue
        if "CreateFile" in l or "OPEN_ALWAYS" in l:
            continue
        if not (l.startswith("exception") and "code=0x80000002" in l):
            out("| " + l)
        w = l.split(" ", 1)[0]
        if w == "exception" and "code=0x80000002" in l:
            # Datatype misalignment (an unaligned floating-point access). The system emulates it when no debugger is
            # attached; it is slow but not fatal. Count it by place and hand it back to the title.
            import re
            m = re.search(r"thread=(0x[0-9a-fA-F]+).*address=(0x[0-9a-fA-F]+)", l)
            if m:
                pc = int(m.group(2), 16)
                misaligned[pc] = misaligned.get(pc, 0) + 1
                if misaligned[pc] == 1:
                    out("  misaligned access at %08x %s (passed to the system; further ones here are only counted)" % (pc, run.symbolize(syms, pc)))
                c.cmd("continue thread=%s exception" % m.group(1))
                c.cmd("go")
                if sum(misaligned.values()) > 2000:
                    out("more than 2000 misaligned accesses; stopping the watch")
                    break
                continue
        if w in run.STOPS:
            try:
                run.report(c, syms, out, l)
            except (EOFError, OSError) as e:
                out("could not read the stopped thread: %r" % (e,))
            if os.environ.get("LOADWATCH_HALT") == "1":
                break
            # Hand the exception back to the title: the 360 build's handler logs it (x360: CRASH lines) and relaunches
            # the dashboard (Aurora), so the console needs no power cycle. Keep listening for those lines a while.
            import re
            m = re.search(r"thread=(0x[0-9a-fA-F]+)", l)
            try:
                if m:
                    c.cmd("continue thread=%s exception" % m.group(1))
                c.cmd("go")
                out("exception passed to the title (its handler returns to the dashboard)")
            except (EOFError, OSError) as e:
                out("could not continue the title: %r" % (e,))
                break
            end = min(end, time.time() + 10)
            continue
        if w == "execution" and "pending" in l:
            c.cmd("go")
    log.close()


if __name__ == "__main__":
    main()
