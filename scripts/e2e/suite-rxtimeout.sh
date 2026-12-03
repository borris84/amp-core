#!/bin/bash
# RX timeout (hub): AMP_RX_TIMEOUT_SEC=5, AMP_RX_TIMEOUT_DROP_SEC=15. Four callers:
# 1001 sends 500 Hz, 1002 700 Hz, 1003 900 Hz, 1004 never talks (it is there to hear
# the beep, a 1 kHz tone).
#   1001 talks 3-15 s: muted at 8 s (the others stop hearing it, they get the beep),
#     it hears nothing while muted (1002 talks 10-14), is told again when it stops,
#     and is heard again after that (1001 talks 22-24, 1002 talks 18-20)
#   1003 holds its key from 27 s: muted at 32, dropped 15 s later
. /e2e/common.sh
export AMP_HTTP_PORT=0 AMP_NET_TEST_BIND_ADDR4=0.0.0.0
SOCK=/tmp/e2e/rxto.sock
RX="$W/bin/amp-rx -s $SOCK"
CALLERS=$W/bin/stream-callers-test
mkdir -p /tmp/e2e
start_node $HUB AMP_IAX_PORT=4570 AMP_CONTROL_SOCKET=$SOCK AMP_RX_TIMEOUT_SEC=5 AMP_RX_TIMEOUT_DROP_SEC=15
grep -o "RX timeout 5 s.*" $LOG/node.log | sed 's/^/  log: /'

SCRIPT="0:1:talk=off,0:2:talk=off,0:3:talk=off,0:4:talk=off,3:1:talk=on,15:1:talk=off,10:2:talk=on,14:2:talk=off"
SCRIPT="$SCRIPT,18:2:talk=on,20:2:talk=off,22:1:talk=on,24:1:talk=off,27:3:talk=on"
STREAM_CALLERS_RX_BUCKET_MS=500 STREAM_CALLERS_ALLOW_END=1 STREAM_CALLERS_SCRIPT="$SCRIPT" \
    $CALLERS 127.0.0.1:4570/999999 52 500,700,900,1000 0.2 > $LOG/rx.log 2>&1 &
CP=$!
for i in $(seq 1 60); do grep -q "All calls up" $LOG/rx.log && break; sleep 0.2; done
T0=$(date +%s.%N)
at() { local d=$(echo "$1 - ($(date +%s.%N) - $T0)" | bc); [ "${d:0:1}" != "-" ] && sleep $d; }

at 11
$RX calls | grep -E "^1001 " | tee $LOG/out.log
grep -q "timed out" $LOG/out.log && echo "  ok   1001 is shown as timed out" || { echo "  FAIL"; fail; }
at 21
$RX calls | grep -E "^1001 " | grep -q "timed out" && { echo "  FAIL still muted"; fail; } || echo "  ok   1001 isn't muted any more"
at 35
$RX calls | grep -E "^1003 " | grep -q "timed out" && echo "  ok   1003 (stuck key) is muted" || { echo "  FAIL"; $RX calls; fail; }
at 50
$RX calls | grep -qE "^1003 " && { echo "  FAIL 1003 wasn't dropped"; fail; } || echo "  ok   1003 was dropped after the drop limit"
wait $CP

echo "---- the hub's log"
grep -E "RX timeout: " $LOG/node.log | sed 's/^.*RX timeout: /  log: /'
grep -q "RX timeout: 1001 is heard again" $LOG/node.log && echo "  ok   told again after it stopped, then heard again" || { echo "  FAIL"; fail; }
$RX "rpt stats 999999" | grep -i "time outs since" | tee $LOG/out.log
grep -qE ": 2$" $LOG/out.log && echo "  ok   both are counted as time-outs" || { echo "  FAIL"; fail; }

python3 - $LOG/rx.log <<'PY' || fail
import sys
rx = {}
for line in open(sys.argv[1]):
    p = line.split()
    if p and p[0] == "RX":
        rx[(int(p[2]), int(p[1]) / 1000.0)] = dict(zip([500, 700, 900, 1000], map(float, p[3:])))
failed = False
def level(call, hz, t0, t1):
    v = [x[hz] for (c, t), x in rx.items() if c == call and t0 <= t < t1]
    return max(v) if v else -120.0
def check(ok, msg):
    global failed
    print(("  ok   " if ok else "  FAIL ") + msg); failed |= not ok
l = level(2, 500, 4, 7.5);   check(l > -30, "1002 hears 1001 before the limit (%.0f dB)" % l)
# (the check runs once a second, so the mute can come up to 1 s after the limit)
l = level(2, 500, 10, 15);   check(l < -60, "and not after it (%.0f dB)" % l)
l = level(4, 1000, 7.5, 10); check(l > -40, "the others get the beep (1004: %.0f dB at 1 kHz)" % l)
# (after the spoken message, whose speech has some 700 Hz in it)
l = level(1, 700, 11.5, 14); check(l < -60, "1001 hears nothing while muted (1002 talking: %.0f dB)" % l)
l = level(1, 700, 18.5, 20); check(l > -30, "1001 hears again once it is unmuted (%.0f dB)" % l)
l = level(2, 500, 22.5, 24); check(l > -30, "and is heard again (%.0f dB)" % l)
l = level(2, 900, 27.5, 31.5); check(l > -30, "1003 is heard before its limit (%.0f dB)" % l)
# (after the beep, a 1 kHz tone close enough to 900 Hz to show a little)
l = level(2, 900, 34, 40);   check(l < -60, "and not after it (%.0f dB)" % l)
sys.exit(1 if failed else 0)
PY
finish
