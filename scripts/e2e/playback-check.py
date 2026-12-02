#!/usr/bin/env python3
"""Checks the playback test (suite-playback.sh).

  playback-check.py <callers.log>

RX lines are "RX <ms> <call> <dB 500 Hz> <dB 700 Hz> <dB 900 Hz>" for every 100 ms that
a call was sent audio (a bucket that is there with nothing in it is the lead-in: the
hub is keyed but quiet). Times are in seconds after all the calls were up.
"""
import sys

LEAD_IN = 0.5
IDLE = 0.5
B = 0.1
rx = {1: {}, 2: {}}
for line in open(sys.argv[1]):
    p = line.split()
    if p and p[0] == "RX" and int(p[2]) in rx:
        rx[int(p[2])][int(p[1]) / 1000.0] = [float(x) for x in p[3:]]
failed = False

def check(ok, msg):
    global failed
    print(("  ok   " if ok else "  FAIL ") + msg)
    if not ok:
        failed = True

def near(a, b, tol):
    return a is not None and b is not None and abs(a - b) <= tol

def on(call, f, t0, t1):
    """The buckets in [t0, t1) where tone f (0 500, 1 700, 2 900 Hz) is there (within
    10 dB of its loudest in the window)."""
    vals = [(t, v[f]) for t, v in rx[call].items() if t0 <= t < t1]
    if not vals:
        return []
    top = max(v for _, v in vals)
    if top < -45:
        return []
    return sorted(t for t, v in vals if v > top - 10)

def span(ts):
    return (ts[0], ts[-1] + B) if ts else (None, None)

def keyed(call, t0, t1):
    return sorted(t for t in rx[call] if t0 <= t < t1)

def fmt(x):
    return "-" if x is None else "%.1f" % x

print("---- A: countdown -h announcement while call 1 talks (4 to 10 s)")
talk = span(on(2, 0, 3, 12))
cd = span(on(2, 1, 4, 15))
an = span(on(2, 2, 4, 15))
print("  call 2 hears: 500 Hz %s-%s, 700 Hz %s-%s, 900 Hz %s-%s" % tuple(map(fmt, talk + cd + an)))
check(cd[0] is not None and talk[0] < cd[0] and cd[1] < talk[1], "the countdown plays while call 1 talks")
check(cd[0] is not None and near(cd[1] - cd[0], 1.0, 0.15), "all of the countdown (1 s)")
check(an[0] is not None and an[0] > talk[1], "the announcement waits for call 1 to stop")
after = [t for t in keyed(2, talk[1], 15)]
first = after[0] if after else None
print("  after call 1 stops at %s: keyed again at %s, the announcement at %s" % (fmt(talk[1]), fmt(first), fmt(an[0])))
check(near(first, talk[1] + IDLE, 0.2), "it waits %.1f s of quiet" % IDLE)
check(near(an[0], first + LEAD_IN, 0.15) if first is not None else False, "then a %.1f s lead-in" % LEAD_IN)
check(an[0] is not None and near(an[1] - an[0], 1.5, 0.15), "all of the announcement (1.5 s)")
c1 = span(on(1, 1, 4, 15))
check(c1[0] is not None and near(c1[0], cd[0], 0.15), "call 1, talking, hears the countdown too")

print("---- B: the same with nobody talking")
k = keyed(2, 15, 21)
cd = span(on(2, 1, 15, 21))
an = span(on(2, 2, 15, 21))
print("  call 2: keyed %s-%s, 700 Hz %s-%s, 900 Hz %s-%s" % tuple(map(fmt, (k[0] if k else None, k[-1] + B if k else None) + cd + an)))
check(bool(k) and near(cd[0], k[0] + LEAD_IN, 0.15), "a %.1f s lead-in" % LEAD_IN)
check(near(cd[1] - cd[0] if cd[0] else None, 1.0, 0.15), "the countdown (1 s)")
check(near(an[0], cd[1], 0.12), "the announcement straight after it")
check(near(an[1] - an[0] if an[0] else None, 1.5, 0.15), "the announcement (1.5 s)")
gaps = [t for t, n in zip(k, k[1:]) if n - t > B * 1.5]
check(bool(k) and not gaps and near(k[-1] + B, an[1], 0.15), "keyed the whole time, no gaps")

print("---- C: two held files back to back (44.1 and 22.05 kHz)")
k = keyed(2, 21, 27)
an = span(on(2, 2, 21, 27))
print("  call 2: keyed %s-%s, 900 Hz %s-%s" % tuple(map(fmt, (k[0] if k else None, k[-1] + B if k else None) + an)))
check(bool(k) and near(an[0], k[0] + LEAD_IN, 0.15), "a lead-in")
check(near(an[1] - an[0] if an[0] else None, 3.0, 0.15), "3 s without a break")
ts = on(2, 2, 21, 27)
check(bool(ts) and all(n - t < B * 1.5 for t, n in zip(ts, ts[1:])), "no gap between them")

print("---- D: a long file stopped")
k = keyed(2, 27, 40)
cd = span(on(2, 1, 27, 40))
print("  call 2: keyed %s-%s, 700 Hz %s-%s" % tuple(map(fmt, (k[0] if k else None, k[-1] + B if k else None) + cd)))
check(cd[0] is not None and 1.0 < cd[1] - cd[0] < 2.5, "it plays until it is stopped (not the whole 10 s)")
check(bool(k) and k[-1] + B < 31.5, "the hub unkeys")

print("PASS" if not failed else "FAILED")
sys.exit(1 if failed else 0)
