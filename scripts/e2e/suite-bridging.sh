#!/bin/bash
# Bridging check (hub): AMP_BRIDGE_CHECK=ON, a grace of 8 s. Four callers say what they
# are linked to ("L" text, as ASL nodes do); nobody talks, so what a caller hears is
# only what is said to it.
#   1001: T2001,T2002 -> warned (only 1001 hears it, with its call sign from the node
#         list), dropped 8 s later
#   1002: T3001, then nothing 4 s later -> warned, then it stays
#   1003: T4001, but it is on the bridgeignore list -> left alone
#   1004: T999999,T1002 (only us and a node connected here) -> not bridging
. /e2e/common.sh
export AMP_HTTP_PORT=0 AMP_NET_TEST_BIND_ADDR4=0.0.0.0
SOCK=/tmp/e2e/br.sock
RX="$W/bin/amp-rx -s $SOCK"
CALLERS=$W/bin/stream-callers-test
mkdir -p /tmp/e2e
echo "1001|N2DYI|Test node|Somewhere" > /tmp/e2e/astdb.txt
cat > /tmp/e2e/br-lists.json <<JSON
{"bridgeignore": {"1003": "a trusted hub"}}
JSON
start_node $HUB AMP_LOOP_CHECK=OFF AMP_IAX_PORT=4570 AMP_CONTROL_SOCKET=$SOCK AMP_LISTS_FILE=/tmp/e2e/br-lists.json \
    AMP_BRIDGE_CHECK=ON AMP_BRIDGE_GRACE_SEC=8 AMP_ASTDB_URL=OFF AMP_ASTDB_FILE=/tmp/e2e/astdb.txt
grep -oE "bridging check on.*|Node list: .*" $LOG/node.log | sed 's/^/  log: /'

SCRIPT="0:1:talk=off,0:2:talk=off,0:3:talk=off,0:4:talk=off"
SCRIPT="$SCRIPT,2:1:links=T2001/T2002,2:2:links=T3001,2:3:links=T4001,2:4:links=T999999/T1002,6:2:links="
STREAM_CALLERS_RX_BUCKET_MS=500 STREAM_CALLERS_ALLOW_END=1 STREAM_CALLERS_SCRIPT="$SCRIPT" \
    $CALLERS 127.0.0.1:4570/999999 16 500,700,900,1000 0.2 > $LOG/rx.log 2>&1 &
CP=$!
for i in $(seq 1 60); do grep -q "All calls up" $LOG/rx.log && break; sleep 0.2; done
T0=$(date +%s.%N)
at() { local d=$(echo "$1 - ($(date +%s.%N) - $T0)" | bc); [ "${d:0:1}" != "-" ] && sleep $d; }

at 5
$RX calls | grep -E "^100[1-4] " | tee $LOG/out.log
grep -E "^1001 " $LOG/out.log | grep -q bridging && echo "  ok   1001 is shown as bridging" || { echo "  FAIL"; fail; }
at 13
$RX calls | grep -E "^100[1-4] " | tee $LOG/out.log
grep -qE "^1001 " $LOG/out.log && { echo "  FAIL 1001 wasn't dropped"; fail; } || echo "  ok   1001 was dropped after the grace period"
for n in 1002 1003 1004; do
    grep -qE "^$n " $LOG/out.log && echo "  ok   $n is still here" || { echo "  FAIL $n was dropped"; fail; }
done
wait $CP

echo "---- the hub's log"
grep -E "Bridging" $LOG/node.log | sed 's/^.*Bridging/  log: Bridging/'
# (the log cuts long lines short)
grep -q "Bridging warning to 1001: Attention, node 1 0 0 1 N 2 D Y I. You are bridging node 2 0 0 1, 2 0 0 2 to 9 9 9 9 9 9. Please disc" $LOG/node.log \
    && echo "  ok   the warning, filled in (its call sign from the node list)" || { echo "  FAIL"; fail; }
grep -q "Bridging: 1002 isn't bringing other nodes in any more, it stays" $LOG/node.log && echo "  ok   1002 unlinked in time" || { echo "  FAIL"; fail; }
grep -qE "Bridging: 100[34] " $LOG/node.log && { echo "  FAIL 1003 or 1004 was warned"; fail; } || echo "  ok   1003 (bridgeignore) and 1004 (only ours) weren't warned"

python3 - $LOG/rx.log <<'PY' || fail
import sys
rx = {}
for line in open(sys.argv[1]):
    p = line.split()
    if p and p[0] == "RX":
        rx[(int(p[2]), int(p[1]) / 1000.0)] = float(p[-1])
def level(call, t0, t1):
    v = [x for (c, t), x in rx.items() if c == call and t0 <= t < t1]
    return max(v) if v else -120.0
failed = False
def check(ok, msg):
    global failed
    print(("  ok   " if ok else "  FAIL ") + msg); failed |= not ok
l = level(1, 2, 10); check(l > -50, "1001 hears its warning (%.0f dB)" % l)
l = level(2, 2, 10); check(l > -50, "1002 hears its own (%.0f dB)" % l)
for c in (3, 4):
    l = level(c, 2, 12); check(l < -70, "%d hears nothing (%.0f dB): the warnings are for those nodes only" % (1000 + c, l))
sys.exit(1 if failed else 0)
PY
finish
