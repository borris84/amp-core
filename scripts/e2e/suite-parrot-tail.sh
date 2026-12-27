#!/bin/bash
# The end of a recording is played back (the parrot's analysis leaves out the last
# 300 ms, the playback doesn't): the caller sends 3 s of 500 Hz and then 0.5 s of
# 900 Hz (a squelch tail) and unkeys, with its audio arriving as it is made and in bursts
# (jitter, short of the 300 ms gap that ends a transmission), so that the parrot's jitter buffer is still holding the end of it when
# the unkey comes.
. /e2e/common.sh
export AMP_IAX_PORT=4570 AMP_HTTP_PORT=0 AMP_NET_TEST_BIND_ADDR4=0.0.0.0 AMP_PARROT_SESSION_LIMIT_SEC=0
CALLERS=$W/bin/stream-callers-test
PORT=4800
start_node $PARROT

# run <burst ms>
run() {
    PORT=$((PORT + 10))
    echo "==== Audio in bursts of ${1} ms"
    STREAM_CALLERS_PORT_BASE=$PORT STREAM_CALLERS_BURST_MS=$1 STREAM_CALLERS_RX_BUCKET_MS=100 STREAM_CALLERS_ALLOW_END=1 \
        STREAM_CALLERS_SCRIPT="0:1:talk=off,0:2:talk=off,0:3:talk=off,22:1:talk=on,25:1:freq=900,25.5:1:talk=off" \
        $CALLERS 127.0.0.1:4570/999999 60 500,700,900 0.2 > $LOG/callers-$1.log 2>&1
    grep -E "Record (start|end)|Recorded to the end|Recording to play" $LOG/node.log | tail -4 | cut -c1-120 | sed 's/^/  log: /'
    python3 - $LOG/callers-$1.log <<'PY' || fail
import sys
rx = {}
for line in open(sys.argv[1]):
    p = line.split()
    if p and p[0] == "RX" and int(p[2]) == 1:
        rx[int(p[1])] = [float(x) for x in p[3:]]
# what came back after the caller unkeyed (25.5 s): the playback
back = {t: v for t, v in rx.items() if t >= 26000}
if not back:
    print("  FAIL nothing played back"); sys.exit(1)
ref = max(v[0] for v in back.values())
dur = lambda f: sum(0.1 * 10 ** ((v[f] - ref) / 10) for v in back.values())
d500, d900 = dur(0), dur(2)
print("  played back: 500 Hz %.2f s, 900 Hz (the tail) %.2f s" % (d500, d900))
# (with bursts, up to 200 ms of the start is lost, by where in a burst it starts)
ok = d500 > 2.6 and d900 > 0.35
print(("  ok   " if ok else "  FAIL ") + "all of it, the tail too")
sys.exit(0 if ok else 1)
PY
}
run 0
run 100
run 200
finish
