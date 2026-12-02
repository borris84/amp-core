#!/usr/bin/env python3
"""Checks who hears whom in the channels test (suite-channels.sh).

  channels-check.py <callers.log>

The callers print "RX <ms> <call> <dB at 500 Hz> <dB at 700 Hz> <dB at 900 Hz>" 
for what each of them hears, a second at a time. Call 1 sends 500 Hz, call 2 700 Hz and
call 3 900 Hz, all of the time, so a tone that is heard means that call is in the same 
channel as the one that hears it. The windows are well after each of the moves (the 
spoken message that comes with a move is over by then).
"""
import sys

TONES = {1: 0, 2: 1, 3: 2}
rx = {}
for line in open(sys.argv[1]):
    p = line.split()
    if p and p[0] == "RX":
        rx[(int(p[1]) // 1000, int(p[2]))] = [float(x) for x in p[3:]]
failed = False

def level(call, other, t0, t1):
    """Average level (dB, power average) of `other`'s tone heard by `call` from second t0 to t1."""
    ps = []
    for t in range(t0, t1):
        v = rx.get((t, call))
        ps.append(10 ** (v[TONES[other]] / 10) if v else 0.0)
    avg = sum(ps) / len(ps)
    import math
    return 10 * math.log10(avg) if avg > 1e-12 else -120.0

def expect(t0, t1, what, hears, silent):
    global failed
    print("  seconds %d-%d: %s" % (t0, t1, what))
    for call, other in hears:
        l = level(call, other, t0, t1)
        ok = l > -30
        print("    %s call %d hears call %d (%.0f dB)" % ("ok  " if ok else "FAIL", call, other, l))
        failed |= not ok
    for call, other in silent:
        l = level(call, other, t0, t1)
        ok = l < -55
        print("    %s call %d doesn't hear call %d (%.0f dB)" % ("ok  " if ok else "FAIL", call, other, l))
        failed |= not ok

if not rx:
    print("FAIL: no RX lines")
    sys.exit(1)
expect(3, 8, "everyone in the main channel", 
    [(1, 2), (1, 3), (2, 1), (2, 3), (3, 1), (3, 2)], [])
expect(21, 29, "calls 2 and 3 are in channel 1, call 1 is in the main channel", 
    [(2, 3), (3, 2)], [(1, 2), (1, 3), (2, 1), (3, 1)])
expect(39, 46, "call 2 is back in the main channel, call 3 is alone in channel 1", 
    [(1, 2), (2, 1)], [(1, 3), (2, 3), (3, 1), (3, 2)])
expect(69, 75, "call 3 was sent back after the idle time: everyone together again", 
    [(1, 2), (1, 3), (2, 1), (2, 3), (3, 1), (3, 2)], [])
print("FAIL" if failed else "PASS")
sys.exit(1 if failed else 0)
