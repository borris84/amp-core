#!/usr/bin/env python3
"""A USRP partner (as DVSwitch's Analog_Bridge) for the tests.

  usrp-peer.py <listen port> <hub's port> <seconds> [action ...]

Packets from the hub are taken on 127.0.0.1:<listen port>, ours go to
127.0.0.1:<hub's port>. Actions (seconds from the start):

  T:tone=HZ:dur=S[:end=unkey|stop][:info=JSON|CALL]   talk: a tone, 20 ms a packet
      (info: a SET_INFO text packet first; end: a keyup 0 header after it, the
      default, or nothing at all)
  T:dtmfpkt=D                                       a DTMF packet
  T:dtmftone=D:dur=S                                a DTMF tone, then a keyup 0 header

It prints:
  RX <ms> <500 Hz dB> <1000 Hz dB> <all dB>   what it heard, every 500 ms
  KEY <ms> / UNKEY <ms>                       the hub keyed / unkeyed (keyup 0)
  INFO <ms> <call>                            a SET_INFO from the hub (its call sign)
  BAD <ms> <why>                              a packet that isn't right
"""
import math, socket, struct, sys, time

listen, hub, secs = int(sys.argv[1]), int(sys.argv[2]), float(sys.argv[3])
actions = []
for a in sys.argv[4:]:
    # (info= is last: JSON has colons)
    a, _, info = a.partition(":info=")
    p = a.split(":")
    d = {"t": float(p[0])}
    for kv in p[1:]:
        k, _, v = kv.partition("=")
        d[k] = v
    if info:
        d["info"] = info
    actions.append(d)

s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
s.bind(("127.0.0.1", listen))
s.setblocking(False)
seq = 0
t0 = time.monotonic()

def now():
    return time.monotonic() - t0

def packet(keyup, ptype, body=b""):
    global seq
    # (the type little endian, as DVSwitch: struct.pack('>i', type << 24))
    h = b"USRP" + struct.pack(">iii", seq, 0, keyup) + struct.pack(">i", 0) + \
        struct.pack("<I", ptype) + struct.pack(">ii", 0, 0)
    seq += 1
    s.sendto(h + body, ("127.0.0.1", hub))

def set_info(call, dmr=3112345, tg=91):
    c = call.encode() + b"\0"
    v = bytes([(dmr >> 16) & 255, (dmr >> 8) & 255, dmr & 255]) + b"\0\0\0\0" + \
        bytes([(tg >> 16) & 255, (tg >> 8) & 255, tg & 255]) + bytes([1, 0]) + c
    return bytes([8, len(v)]) + v

DTMF = {"1": (697, 1209), "2": (697, 1336), "3": (697, 1477), "4": (770, 1209),
        "5": (770, 1336), "6": (770, 1477), "7": (852, 1209), "8": (852, 1336),
        "9": (852, 1477), "0": (941, 1336), "*": (941, 1209), "#": (941, 1477)}

# Each action as packets at times: (time, keyup, type, body)
sched = []
for a in actions:
    t = a["t"]
    if "tone" in a or "dtmftone" in a:
        if "info" in a:
            sched.append((t - 0.05, 0, 2, set_info(a["info"])))
        freqs = [float(a["tone"])] if "tone" in a else list(DTMF[a["dtmftone"]])
        amp = 0.3 if "tone" in a else 0.2
        n = int(round(float(a["dur"]) / 0.02))
        for i in range(n):
            pcm = b"".join(struct.pack("<h", int(32767 * amp * sum(
                math.sin(2 * math.pi * f * (i * 160 + k) / 8000) for f in freqs)))
                for k in range(160))
            sched.append((t + i * 0.02, 1, 0, pcm))
        if a.get("end", "unkey") == "unkey":
            sched.append((t + n * 0.02, 0, 0, b""))
    elif "dtmfpkt" in a:
        sched.append((t, 0, 1, a["dtmfpkt"].encode()))
sched.sort(key=lambda x: x[0])

def goertzel(x, f):
    w = 2 * math.pi * f / 8000
    c = 2 * math.cos(w)
    s1 = s2 = 0.0
    for v in x:
        s0 = v + c * s1 - s2
        s2, s1 = s1, s0
    mag = math.sqrt(max(s1 * s1 + s2 * s2 - c * s1 * s2, 0))
    return 20 * math.log10(max(2 * mag / len(x) / 32768, 1e-6))

def rms(x):
    return 20 * math.log10(max(math.sqrt(sum(v * v for v in x) / len(x)) * math.sqrt(2) / 32768, 1e-6))

buckets = {}
keyed = False
i = 0
while now() < secs:
    while i < len(sched) and sched[i][0] <= now():
        packet(sched[i][1], sched[i][2], sched[i][3])
        i += 1
    try:
        data = s.recv(2048)
    except BlockingIOError:
        time.sleep(0.002)
        continue
    ms = int(now() * 1000)
    if len(data) < 32 or data[:4] != b"USRP":
        print("BAD %d not a USRP packet" % ms)
        continue
    keyup = struct.unpack(">i", data[12:16])[0]
    ptype = struct.unpack("<I", data[20:24])[0]
    body = data[32:]
    if ptype == 0:
        if len(body) == 320:
            if not keyed:
                print("KEY %d" % ms)
                keyed = True
            if keyup != 1:
                print("BAD %d voice with keyup %d" % (ms, keyup))
            x = struct.unpack("<160h", body)
            b = buckets.setdefault(ms // 500 * 500, [-120.0, -120.0, -120.0])
            b[0] = max(b[0], goertzel(x, 500))
            b[1] = max(b[1], goertzel(x, 1000))
            b[2] = max(b[2], rms(x))
        elif len(body) == 0 and keyup == 0:
            print("UNKEY %d" % ms)
            keyed = False
        else:
            print("BAD %d voice of %d bytes, keyup %d" % (ms, len(body), keyup))
    elif ptype == 2:
        if len(body) >= 15 and body[0] == 8 and body[1] == len(body) - 2:
            call = body[14:body.index(b"\0", 14)].decode()
            print("INFO %d %s" % (ms, call))
        else:
            print("BAD %d text %r" % (ms, body))
    else:
        print("BAD %d type %d" % (ms, ptype))
    sys.stdout.flush()
for k in sorted(buckets):
    print("RX %d %.1f %.1f %.1f" % (k, *buckets[k]))
