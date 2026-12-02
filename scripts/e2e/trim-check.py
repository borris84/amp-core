#!/usr/bin/env python3
"""Checks the squelch trim test (suite-trim.sh).

  trim-check.py <callers.log> <trim ms of each burst, comma separated> [baseline_ms]

Call 1 sends bursts that are 3.5 s of a 500 Hz tone and then 0.5 s of 900 Hz (the "squelch
tail"), at 4, 14 and 24 s (after all the calls are up) for the first run of the test.
Call 2 listens (RX lines every 100 ms). With a trim of D ms what is heard should start
D ms later than with none, end when the sender stopped, so that the last D ms (the tail)
aren't there: 500 Hz for 3.5 - D seconds if D is less than the tail...
"""
import sys

starts = [float(x) for x in sys.argv[3].split(",")] if len(sys.argv) > 3 and "," in sys.argv[3] else None
trims = [int(x) for x in sys.argv[2].split(",")]
baseline = float(sys.argv[3]) if len(sys.argv) > 3 and "," not in sys.argv[3] else None
rx = {}
for line in open(sys.argv[1]):
    p = line.split()
    if p and p[0] == "RX" and int(p[2]) == 2:
        rx[int(p[1])] = [float(x) for x in p[3:]]
failed = False

def check(ok, msg):
    global failed
    print(("  ok   " if ok else "  FAIL ") + msg)
    if not ok:
        failed = True

def heard(t0, t1, f):
    """The times (ms) at which tone f (0 = 500 Hz, 2 = 900 Hz) is clearly there in [t0, t1)."""
    return sorted(t for t, v in rx.items() if t0 <= t < t1 and v[f] > -28)

def duration(t0, t1, f, ref):
    """How long tone f is there in [t0, t1) (seconds): the power in each bucket compared 
    with the power of the tone when it is steady, so that the splash at the start of a
    tone, and the bucket that has both tones in it, count for what they are worth."""
    return sum(0.1 * 10 ** ((v[f] - ref) / 10) for t, v in rx.items() if t0 <= t < t1)

# The level of the tone when it is steady
ref = max(v[0] for v in rx.values())

# Bursts are at 4, 14, 24 s unless this is the single burst after a restart
bursts = [4000, 14000, 24000][:len(trims)] if baseline is None else [4000]
lat0 = None
end0 = None
for n, (t, d) in enumerate(zip(bursts, trims)):
    f500 = heard(t - 1000, t + 6000, 0)
    f900 = heard(t - 1000, t + 6000, 2)
    main = duration(t - 1000, t + 6000, 0, ref)
    tail = duration(t - 1000, t + 6000, 2, ref)
    print("  burst %d (trim %d ms): 500 Hz %s for %.2f s, 900 Hz %s for %.2f s" % (n + 1, d, 
        ("%d-%d ms" % (f500[0], f500[-1] + 100)) if f500 else "none", main,
        ("%d-%d ms" % (f900[0], f900[-1] + 100)) if f900 else "none", tail))
    check(bool(f500), "burst %d: the tone is heard" % (n + 1))
    if not f500:
        continue
    lat = f500[0] - t
    end = (f900[-1] if f900 else f500[-1]) + 100 - t
    if n == 0 and baseline is None:
        lat0, end0 = lat, end
        print("LAT %d" % lat)
    ref_lat = lat0 if baseline is None else baseline
    check(abs((lat - ref_lat) - d) < 150, 
        "burst %d: starts %d ms later than with no trim (want %d)" % (n + 1, lat - ref_lat, d))
    if baseline is None:
        check(abs(end - end0) < 150, "burst %d: ends at the same time as with no trim (%d ms)" % (n + 1, end - end0))
    # What the tail was with no trim, as measured (it is a little over 0.5 s: the sender's
    # tick), less what the trim takes off
    if n == 0 and baseline is None:
        tail0 = tail
    base_tail = tail0 if baseline is None else 0.5
    want_tail = max(0.0, base_tail - d / 1000.0)
    check(abs(tail - want_tail) < 0.12, "burst %d: %.2f s of the tail is heard (want %.2f)" % (n + 1, tail, want_tail))
    want_main = 3.5 - max(0.0, d / 1000.0 - 0.5)
    check(abs(main - want_main) < 0.15, "burst %d: %.2f s of the main part (want %.2f)" % (n + 1, main, want_main))
print("PASS" if not failed else "FAIL")
sys.exit(1 if failed else 0)
