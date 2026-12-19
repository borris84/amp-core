#!/usr/bin/env python3
"""messages-check.py warning|greeting|none <callers.log>: see suite-messages.sh"""
import sys

what = sys.argv[1]
rx = {}
for line in open(sys.argv[2]):
    p = line.split()
    if p and p[0] == "RX":
        rx[(int(p[2]), int(p[1]))] = [float(x) for x in p[3:]]
tone = 1 if what == "warning" else 0   # which column is the 3 kHz
failed = not rx

def check(ok, msg):
    global failed
    print(("  ok   " if ok else "  FAIL ") + msg)
    failed = failed or not ok

def has_tone(call, t): return (call, t) in rx and rx[(call, t)][tone] > -30
def speech(call, t): return (call, t) in rx and rx[(call, t)][-1] > -45 and not has_tone(call, t)
def share(f, call, a, b):
    r = range(a, b, 100)
    return sum(f(call, t) for t in r) / max(1, len(r))

if what == "none":
    check(share(has_tone, 1, 500, 14000) == 1, "the conference is heard all the time")
else:
    end = 18000 if what == "warning" else 14500
    start = 4000 if what == "warning" else 0
    quiet = [t for t in range(start, end, 100) if not has_tone(1, t)]
    check(bool(quiet), "there is a time without the conference")
    a, b = (quiet[0], quiet[-1] + 100) if quiet else (0, 100)
    talk = [t for t in range(a, b, 100) if speech(1, t)]
    print("  without the conference %d-%d ms, speech in %d of its 100 ms pieces" % (a, b, len(talk)))
    check(len(talk) >= 15, "the message is heard in it")
    check(share(has_tone, 1, a + 100, b - 100) == 0, "with none of the conference from start to end")
    check(b < end - 1500 and share(has_tone, 1, b, end) == 1, "and the conference is heard after it")
    check(talk and b - talk[-1] <= 1500, "soon after it")
    if what == "warning":
        check(share(has_tone, 1, 1000, 4000) == 1, "the conference is heard before it")
        check(share(has_tone, 3, 1000, 18000) == 1, "another caller hears the conference all the time")
    else:
        check(a <= 200, "nothing of the conference before the greeting")
        check(talk and talk[0] >= 2000, "which starts after its delay")
print("FAIL" if failed else "PASS")
sys.exit(failed)
