#!/usr/bin/env python3
"""Reads the "TIMELINE:" line that stream-callers-test prints and checks it.

  timeline.py <callers.log> <expected kinds> [lead_min lead_max]

The kinds are the pieces of what the node sent back after the caller stopped 
talking, as letters in order: S speech, T the caller's recording. Quiet between 
them isn't a piece, but the quiet before the first one is the "lead" (the 
wait before anything is sent), which must be between lead_min and lead_max ms if 
those are given. Short quiet moments in speech (between words) belong to the 
speech. Prints the lead in ms as "LEAD <ms>".
"""
import re, sys

line = [l for l in open(sys.argv[1]) if l.startswith("TIMELINE:")]
if not line:
    print("FAIL: no TIMELINE in the output")
    sys.exit(1)
runs = [(r.split(":")[0], int(r.split(":")[1])) for r in line[-1].split()[1:]]
print("  raw:", " ".join("%s%d" % r for r in runs))
# What comes after the node starts sending
while runs and runs[0][0] == "G":
    runs.pop(0)
# The quiet before the first sound is the lead
lead = 0
while runs and runs[0][0] == "_":
    lead += runs.pop(0)[1]
# A blip of under 100 ms (a frame or so that looks like the other thing) is nothing
joined = []
for k, ms in runs:
    k = "_" if k in "ST" and ms < 100 else k
    # (a few in a row are one quiet moment)
    if joined and joined[-1][0] == k == "_":
        joined[-1] = (k, joined[-1][1] + ms)
    else:
        joined.append((k, ms))
runs = joined
# Quiet shorter than 600 ms between two bits of speech is part of the speech
merged = []
for i, (k, ms) in enumerate(runs):
    if k == "_" and 0 < i < len(runs) - 1 and runs[i - 1][0] == "S" and runs[i + 1][0] == "S" and ms < 600:
        k = "S"
    if merged and merged[-1][0] == k:
        merged[-1] = (k, merged[-1][1] + ms)
    else:
        merged.append((k, ms))
pieces = [(k, ms) for k, ms in merged if k in "ST" and ms >= 150]
kinds = "".join(k for k, _ in pieces)
print("  pieces:", " ".join("%s%d" % p for p in pieces), " lead", lead)
print("LEAD %d" % lead)
ok = kinds == sys.argv[2]
if not ok:
    print("FAIL: expected %s, got %s" % (sys.argv[2], kinds))
if len(sys.argv) > 4:
    lo, hi = int(sys.argv[3]), int(sys.argv[4])
    if not lo <= lead <= hi:
        print("FAIL: lead %d ms isn't between %d and %d" % (lead, lo, hi))
        ok = False
print("PASS" if ok else "FAIL")
sys.exit(0 if ok else 1)
