#!/usr/bin/env python3
"""Checks the WAV files in the parrot's archive folder (see suite-archive.sh).

  wav-check.py <dir> <label> <rate> <count> <seconds> <hz>

There must be <count> files named YYYY-MM-DD-HH-MM-SS-<label>.wav, each a mono 
16-bit WAV at <rate> Hz about <seconds> long, that has the tone of <hz> in it 
and nothing else (it is what the caller sent, not what the parrot said).
"""
import math, os, re, struct, sys, time

d, label, rate, count, seconds, hz = sys.argv[1], sys.argv[2], int(sys.argv[3]), int(sys.argv[4]), float(sys.argv[5]), float(sys.argv[6])
failed = False

def check(ok, msg):
    global failed
    print(("  ok   " if ok else "  FAIL ") + msg)
    if not ok:
        failed = True

pat = re.compile(r"^(\d{4})-(\d\d)-(\d\d)-(\d\d)-(\d\d)-(\d\d)-%s(-\d+)?\.wav$" % re.escape(label))
names = sorted(n for n in os.listdir(d) if pat.match(n))
check(len(names) == count, "%d file(s) for %s (want %d): %s" % (len(names), label, count, ", ".join(names)))
now = time.time()
for n in names:
    m = pat.match(n)
    t = time.mktime(tuple(int(x) for x in m.groups()[:6]) + (0, 0, -1))
    check(abs(now - t) < 600, "%s: the time in the name is now (local time)" % n)
    data = open(os.path.join(d, n), "rb").read()
    ok = len(data) > 44 and data[:4] == b"RIFF" and data[8:16] == b"WAVEfmt " and data[36:40] == b"data"
    check(ok, "%s: a WAV file" % n)
    if not ok:
        continue
    fmt, ch, sr, byterate, align, bits = struct.unpack("<HHIIHH", data[20:36])
    size = struct.unpack("<I", data[40:44])[0]
    pcm = struct.unpack("<%dh" % ((len(data) - 44) // 2), data[44:])
    check((fmt, ch, bits) == (1, 1, 16), "%s: mono 16-bit PCM" % n)
    check(sr == rate and byterate == rate * 2, "%s: %d Hz (want %d)" % (n, sr, rate))
    check(size == len(data) - 44 and struct.unpack("<I", data[4:8])[0] == len(data) - 8, 
        "%s: the sizes in the header are right" % n)
    dur = len(pcm) / rate
    check(abs(dur - seconds) < 0.4, "%s: %.2f s long (want about %.1f)" % (n, dur, seconds))
    # How much of it is the tone, and how loud: if the parrot's speech were in it
    # the tone wouldn't be all of it
    seg = pcm[int(0.3 * rate):int(-0.3 * rate)] or pcm
    w = 2 * math.pi * hz / rate
    re_ = sum(x * math.cos(w * i) for i, x in enumerate(seg))
    im = sum(x * math.sin(w * i) for i, x in enumerate(seg))
    amp = 2 * math.hypot(re_, im) / len(seg)
    power = sum(x * x for x in seg) / len(seg)
    frac = (amp * amp / 2) / power if power else 0
    check(frac > 0.95, "%s: %.0f%% of it is the %g Hz tone (peak %.0f)" % (n, frac * 100, hz, amp))
    check(0.15 * 32767 < amp < 0.25 * 32767, "%s: at the level that was sent" % n)
print("PASS" if not failed else "FAIL")
sys.exit(1 if failed else 0)
