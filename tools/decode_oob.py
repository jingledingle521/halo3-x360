"""Decode the out-of-band System Link messages (join, connect, refusals, ...) in a PC build or Xenia trace.

  decode_oob.py <log> [text]   text: start at the last line containing it
From HALO3_LAN_TRACE lines ("system link: sent|received udp|vdp ... size N at T: <hex>"); runs of the same line are
counted. docs/CROSSPLAY.md.
"""
import re, sys, collections
names = "ping pong broadcast_search broadcast_reply connect_request connect_refuse connect_establish connect_closed join_request peer_connect join_abort join_refuse leave_session leave_acknowledge session_disband session_boot host_handoff peer_handoff host_transition host_reestablish host_decline peer_reestablish peer_establish election election_refuse time_synchronize membership_update peer_properties delegate_leadership boot_machine player_add player_refuse player_remove player_properties parameters_update parameters_request view_establishment player_acknowledge synchronous_update synchronous_playback_control".split()
path, start = sys.argv[1], (sys.argv[2] if len(sys.argv) > 2 else None)
lines = open(path, errors="replace").read().split("\n")
if start:
    idx = max(i for i, l in enumerate(lines) if start in l) if any(start in l for l in lines) else 0
    lines = lines[idx:]
seq = []
for l in lines:
    m = re.search(r"system link: (sent|received|dropped|taken) (udp|vdp) (\d+)->(\d+) peer (\S+) size (\d+)(?: error (\d+))? at \d+: ([0-9a-f]*)", l)
    if m:
        d, proto, sp, dp, peer, size, err, hexs = m.groups()
        if d == "taken": continue
        if proto == "vdp" or not hexs:
            seq.append("%s %s %s->%s size %s%s" % (d, proto, sp, dp, size, " ERR "+err if err else "")); continue
        bits = "".join(format(b, "08b") for b in bytes.fromhex(hexs))
        if bits[0] != "1": seq.append("%s udp(non-oob) %s" % (d, hexs[:16])); continue
        t = int(bits[1:9], 2)
        nm = names[t] if t < len(names) else str(t)
        extra = ""
        if t in (4,): extra = " id=%d flags=%d" % (int(bits[25:57],2), int(bits[57:61],2))
        if t == 11: extra = " reason=%d" % int(bits[89:94],2)
        seq.append("%s %s%s%s" % (d, nm, extra, " ERR "+err if err else ""))
        continue
    m = re.search(r"system link: (peer .*|heard .*|QoS .*)", l)
    if m: seq.append("   " + m.group(1)[:110])
prev=None; n=0
for s in seq:
    if s == prev: n += 1; continue
    if prev is not None: print(prev, "x%d" % n if n > 1 else "")
    prev = s; n = 1
if prev: print(prev, "x%d" % n if n > 1 else "")
