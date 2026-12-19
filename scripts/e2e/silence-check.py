#!/usr/bin/env python3
"""Checks what suite-silence.sh's calls heard: silence-check.py <callers.log>

A 100 ms bucket with no RX line is one in which the hub sent nothing (not keyed)."""
import sys

rx = {}
for line in open(sys.argv[1]):
    p = line.split()
    if p and p[0] == "RX":
        rx[(int(p[2]), int(p[1]))] = [float(x) for x in p[3:]]
failed = not rx

def check(ok, msg):
    global failed
    print(("  ok   " if ok else "  FAIL ") + msg)
    failed = failed or not ok

def keyed(call, t0, t1):
    """The share of [t0, t1) seconds in which the call was sent audio"""
    b = range(round(t0 * 1000), round(t1 * 1000), 100)
    return sum((call, t) in rx for t in b) / len(b)

def level(call, tone, t0, t1):
    v = [rx[(call, t)][tone] for t in range(round(t0 * 1000), round(t1 * 1000), 100) if (call, t) in rx]
    return sum(v) / len(v) if v else -999

for c in (2, 3):
    k = keyed(c, 2.5, 9.9)
    check(k == 1, "call %d stays keyed through call 1's 6 s pause (%d%%)" % (c, k * 100))
    check(level(c, 0, 5, 8) < -60, "call %d hears nothing in it" % c)
    check(level(c, 0, 9.4, 9.9) > -25, "call %d hears call 1 after it" % c)
    check(keyed(c, 10.6, 11.9) == 0, "call %d is unkeyed when call 1 unkeys" % c)
a, b = level(3, 1, 12.5, 13.8), level(3, 1, 18.5, 19.8)
check(abs(a - b) < 0.5, "call 2 is as loud while call 1 is in a pause (%.1f, %.1f dB)" % (a, b))
check(keyed(1, 24.5, 28.8) == 1, "a station that never unkeys: its pause is kept at first")
check(keyed(1, 29.6, 31.9) == 0, "... but not after 5 s")
check(level(1, 2, 32.4, 32.9) > -25, "... and it is heard when it talks again")
print("FAIL" if failed else "PASS")
sys.exit(failed)
