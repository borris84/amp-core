#!/usr/bin/env python3
"""Looks at what the stats stub (stats-stub.py) received.

  stats-check.py report <log> name=min:max ...   
      The last full report (the one that has the totals): each value has to be 
      between min and max. For nodes use nodes=has:T1001 or nodes=empty,
      for the version apprptvers=starts:amp-hub-.
      Also checks that all the names app_rpt sends are there.
  stats-check.py keyposts <log> <sinceSeconds>
      Key/unkey reports since that many seconds ago: there has to be one 
      with keyed=1 and a later one with keyed=0.
"""
import sys, time
from urllib.parse import parse_qs

NAMES = ["node", "time", "seqno", "nodes", "apprptvers", "apprptuptime", "totalkerchunks", 
    "totalkeyups", "totaltxtime", "timeouts", "totalexecdcommands", "keyed", "keytime"]
failed = False

def check(ok, msg):
    global failed
    print(("  ok   " if ok else "  FAIL ") + msg)
    if not ok:
        failed = True

def load(path):
    out = []
    for line in open(path):
        ts, _, q = line.rstrip("\n").partition(" ")
        d = {k: v[0] for k, v in parse_qs(q, keep_blank_values=True).items()}
        out.append((float(ts), d))
    return out

def report(path, specs):
    full = [(t, d) for t, d in load(path) if "totalkeyups" in d]
    check(len(full) > 0, "a full report arrived (%d so far)" % len(full))
    if not full:
        return
    t, d = full[-1]
    print("  last report: " + " ".join("%s=%s" % (k, d.get(k)) for k in NAMES[3:]))
    check(all(n in d for n in NAMES), "has every name app_rpt sends")
    seqs = [int(x["seqno"]) for _, x in load(path)]
    check(seqs == sorted(set(seqs)), "seqno goes up (%s)" % seqs[-6:])
    for spec in specs:
        name, _, want = spec.partition("=")
        have = d.get(name, "")
        if name == "nodes":
            if want == "empty":
                check(have == "", "nodes is empty (%r)" % have)
            else:
                check(want.partition(":")[2] in have.split(","), "nodes has %s (%r)" % (want.partition(":")[2], have))
        elif name == "apprptvers":
            start = want.partition(":")[2]
            check(have.startswith(start) and len(have) > len(start), "the version starts with %s (%r)" % (start, have))
        else:
            lo, _, hi = want.partition(":")
            v = float(have) if have != "" else float("nan")
            check(float(lo) <= v <= float(hi), "%s = %s (want %s to %s)" % (name, have, lo, hi))

def keyposts(path, since):
    keys = [(t, d) for t, d in load(path) if "nodes" not in d and "keyed" in d and t >= time.time() - since]
    print("  %d key reports: %s" % (len(keys), " ".join(d["keyed"] for _, d in keys)))
    on = [i for i, (_, d) in enumerate(keys) if d["keyed"] == "1"]
    off = [i for i, (_, d) in enumerate(keys) if d["keyed"] == "0"]
    check(bool(on), "a report with keyed=1")
    check(bool(off) and (not on or off[-1] > on[0]), "a later report with keyed=0")

def main():
    a = sys.argv
    if len(a) >= 3 and a[1] == "report":
        report(a[2], a[3:])
    elif len(a) >= 4 and a[1] == "keyposts":
        keyposts(a[2], float(a[3]))
    else:
        print(__doc__)
        return 2
    print("PASS" if not failed else "FAIL")
    return 1 if failed else 0

sys.exit(main())
