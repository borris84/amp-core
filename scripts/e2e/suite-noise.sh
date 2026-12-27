#!/bin/bash
# Noise check, two hubs at the same time:
#   A (4570): AMP_NOISE_CHECK=ON, a message of its own with the noise first
#     1001 sends hash at 3-8, 11-16 and 19-24 s: muted after 2 s each time, and after the third
#          it is told so, hears its noise and is dropped
#     1002 only listens
#     1003 sends mains buzz at 44-49 (muted) and its tone (900 Hz) at 52-57 (not)
#   B (4571): dropped after one, the default message, and 1002 is on the ignore list
#     1001 sends hash at 3-7, 1002 at 9-14 (heard, all of it)
. /e2e/common.sh
export AMP_HTTP_PORT=0 AMP_NET_TEST_BIND_ADDR4=0.0.0.0 AMP_ASTDB_URL=OFF AMP_ASTDB_FILE=/tmp/e2e/noise-astdb.txt AMP_NOISE_CHECK=ON
CALLERS=$W/bin/stream-callers-test
mkdir -p /tmp/e2e
echo "1001|N2DYI|Test node|Somewhere" > /tmp/e2e/noise-astdb.txt
start_node $HUB AMP_IAX_PORT=4570 AMP_CONTROL_SOCKET=/tmp/e2e/noise-a.sock \
    AMP_NOISE_WARNING='$clip Node $node $call, that was you. Check your equipment, says $our_node.'
env AMP_IAX_PORT=4571 AMP_CONTROL_SOCKET=/tmp/e2e/noise-b.sock AMP_NOISE_STRIKES=1 AMP_NOISE_IGNORE=1002 \
    $HUB > $LOG/hub-b.log 2>&1 &
PB=$!
sleep 3
grep -ohE "noise check on.*" $LOG/node.log $LOG/hub-b.log | sed 's/^/  log: /'

OFF="0:1:talk=off,0:2:talk=off,0:3:talk=off"
A="$OFF,2:1:noise=hash,3:1:talk=on,8:1:talk=off,11:1:talk=on,16:1:talk=off,19:1:talk=on,24:1:talk=off"
A="$A,43:3:noise=buzz,44:3:talk=on,49:3:talk=off,50:3:noise=off,52:3:talk=on,57:3:talk=off"
B="$OFF,2:1:noise=hash,3:1:talk=on,7:1:talk=off,8:2:noise=hash,9:2:talk=on,14:2:talk=off"
export STREAM_CALLERS_RX_BUCKET_MS=500 STREAM_CALLERS_ALLOW_END=1
STREAM_CALLERS_SCRIPT="$A" $CALLERS 127.0.0.1:4570/999999 59 500,700,900 0.2 > $LOG/rx-a.log 2>&1 &
CA=$!
STREAM_CALLERS_PORT_BASE=4720 STREAM_CALLERS_SCRIPT="$B" $CALLERS 127.0.0.1:4571/999999 40 500,700,900 0.2 > $LOG/rx-b.log 2>&1 &
CB=$!
for i in $(seq 1 100); do grep -q "All calls up" $LOG/rx-a.log && break; sleep 0.1; done
RX="$W/bin/amp-rx -s /tmp/e2e/noise-a.sock"
sleep 7
$RX calls | grep -E "^1001 " | tee $LOG/out.log
grep -q "noise mute" $LOG/out.log && echo "  ok   1001 is shown as muted" || { echo "  FAIL"; fail; }
sleep 33
$RX calls | grep -E "^100" | tee $LOG/out.log
grep -q "^1001 " $LOG/out.log && { echo "  FAIL 1001 is still here"; fail; } || echo "  ok   1001 was dropped"
grep -q "^1003 " $LOG/out.log && echo "  ok   the others weren't" || { echo "  FAIL"; fail; }
wait $CA $CB

echo "---- the logs"
grep -hE "Noise" $LOG/node.log | sed 's/^.*Noise/  A: Noise/'
grep -hE "Noise" $LOG/hub-b.log | sed 's/^.*Noise/  B: Noise/'
has() { grep -qF "$2" $1 && echo "  ok   $3" || { echo "  FAIL $3"; fail; }; }
has $LOG/node.log "Noise warning to 1001: (the noise) Node 1 0 0 1 N 2 D Y I, that was you." "A: the noise first, then the words"
has $LOG/node.log "1003 sends nothing but mains buzz, muted until it stops transmitting (1 of 3)" "A: buzz is known as that"
has $LOG/hub-b.log "Noise warning to 1001: Attention, node 1 0 0 1 N 2 D Y I. You are sending noise to 9 9 9 9 9 9" "B: the default message"
has $LOG/hub-b.log "Noise: 1001 has been told, dropped" "B: dropped after one"
[ $(grep -c "1001 sends nothing but noise" $LOG/node.log) -eq 3 ] && echo "  ok   A: three times" || { echo "  FAIL"; fail; }
[ $(grep -c "sends nothing but" $LOG/node.log) -eq 4 ] && echo "  ok   A: and nothing else, not the tone" || { echo "  FAIL"; fail; }
grep -q "1002 sends" $LOG/hub-b.log && { echo "  FAIL ignored node muted"; fail; } || echo "  ok   B: not the node on the ignore list"

python3 - $LOG <<'PY' || fail
import sys
failed = False
def check(ok, msg):
    global failed
    print(("  ok   " if ok else "  FAIL ") + msg); failed |= not ok
def load(name):
    rx = {}
    for line in open(sys.argv[1] + "/rx-" + name + ".log"):
        p = line.split()
        if p and p[0] == "RX":
            rx[(int(p[2]), int(p[1]) / 1000.0)] = float(p[-1])
    return rx
a, b = load("a"), load("b")
def heard(rx, call, t0, t1, db=-50):
    return sorted(t for (c, t), v in rx.items() if c == call and t0 <= t < t1 and v > db)
for t in 3, 11, 19:
    h = len(heard(a, 2, t - 1, t + 7)) / 2
    check(2 <= h <= 3, "A: 1002 hears %.1f s of the 5 s of noise at %d s" % (h, t))
h = heard(a, 2, 26, 43); check(not h, "A: and nothing of what 1001 is told")
h = heard(a, 1, 3, 24);  check(not h, "A: 1001 hears nothing before it has stopped the third time (%s)" % h)
print("  (its greeting: %s)" % heard(a, 1, 0, 3))
h = heard(a, 1, 24, 43)
check(len(h) >= 12, "A: then it hears its noise and the message (%.1f s, from %.1f to %.1f)" % (len(h) / 2, h[0] if h else 0, h[-1] if h else 0))
# The noise: 3 s of it, at one level, before the words
v = [a[(1, t)] for t in h[1:6]]
check(len(v) == 5 and max(v) - min(v) < 2, "A: the noise comes first (%s dB)" % " ".join("%.0f" % x for x in v))
h = len(heard(a, 2, 43, 51)) / 2;  check(2 <= h <= 3, "A: 1002 hears %.1f s of the 5 s of buzz" % h)
h = len(heard(a, 2, 51, 59)) / 2;  check(h >= 5, "A: and %.1f s of the 5 s of a tone" % h)
h = len(heard(b, 3, 8.5, 16)) / 2; check(h >= 5, "B: 1003 hears %.1f s of the 5 s of noise from the ignored node" % h)
h = len(heard(b, 1, 9, 40)) / 2;  check(h >= 5, "B: 1001 is told (%.1f s)" % h)
sys.exit(1 if failed else 0)
PY
kill $PB 2>/dev/null
finish
