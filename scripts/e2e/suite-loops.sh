#!/bin/bash
# Loops (hub): two links that lead to each other. The one that reaches fewer nodes (or
# the newer) is told and dropped (the bridgeignore list doesn't matter; AMP_LOOP_KEEP does), one that goes away in time stays, and a
# node that is in the network already isn't dialed. And link lists go out as soon
# as they change.
. /e2e/common.sh
export AMP_IAX_PORT=4570 AMP_HTTP_PORT=0 AMP_NET_TEST_BIND_ADDR4=0.0.0.0
SOCK=/tmp/e2e/loops.sock
RX="$W/bin/amp-rx -s $SOCK"
export STREAM_CALLERS_FIRST=2001 STREAM_CALLERS_PRINT_LINKS=1 STREAM_CALLERS_ALLOW_END=1 STREAM_CALLERS_RX_BUCKET_MS=500
mkdir -p /tmp/e2e
echo '{"bridgeignore": {"2002": "a trusted hub"}}' > /tmp/e2e/loops-lists.json
ok() { local m=$1; shift; "$@" && echo "  ok   $m" || { echo "  FAIL $m"; fail; }; }
no() { ! "$@"; }
logged() { grep -qE "$1" $LOG/node.log; }
here() { $RX calls | grep -qE "^$1 "; }
callers() {  # script seconds
    local quiet="0:1:talk=off,0:2:talk=off,0:3:talk=off"
    STREAM_CALLERS_SCRIPT="$quiet,$1" $W/bin/stream-callers-test 127.0.0.1:4570/999999 $2 500,700,900 0.2 > $LOG/rx.log 2>&1 &
    CP=$!
    for i in $(seq 1 100); do grep -q "All calls up" $LOG/rx.log && break; sleep 0.1; done
    T0=$(date +%s.%N)
}
at() { local d=$(echo "$1 - ($(date +%s.%N) - $T0)" | bc); [ "${d:0:1}" != "-" ] && sleep $d; }
told() { grep "^LINKS $1 " $LOG/rx.log | tail -1 | grep -q "$2"; }
hub() { rm -f $SOCK /tmp/e2e/loops-links.json; start_node $HUB AMP_CONTROL_SOCKET=$SOCK AMP_LOOP_GRACE_SEC=4 \
    AMP_LISTS_FILE=/tmp/e2e/loops-lists.json AMP_LINKS_FILE=/tmp/e2e/loops-links.json "$@"; }

echo "==== 2001 and 2002 lead to each other; 2003 and 7001 behind it are only in their lists"
hub
callers "3:3:links=T7001,6:1:links=T2002/T2003/T7001,6:2:links=T2001/T2003/T7001" 36
at 4.8
ok "a change is sent within 2 s (7001)" told 1 T7001
at 7.8
ok "and the next one (2002, behind 2001)" told 3 T2002
ok "found, 2002 is the newer one" logged "Loop: 2002 and 2001 lead to each other"
$RX "rpt show variables 999999" | grep -E "LINKS" | tee $LOG/vars.log
ok "RPT_LINKS has 7001, RPT_ALINKS doesn't" test "$(grep -c 7001 $LOG/vars.log)" = 1
$RX "rpt cmd 999999 ilink 3 7001" | tee $LOG/out.log
ok "7001 isn't dialed" grep -q "already in the network, through 200[123]" $LOG/out.log
$RX "rpt cmd 999999 ilink 13 7001" | tee $LOG/out.log
ok "nor as a permanent link, for now" grep -q "it is dialed when it isn't" $LOG/out.log
ok "nothing was dialed" no logged "dialing 7001"
at 33
ok "2002 was told" logged "Loop: 2002 still makes a loop with 2001"
ok "and dropped, though it is on the bridgeignore list" no here 2002
ok "2001 is still here" here 2001
ok "2003 is still here, it isn't in the loop" here 2003
ok "the permanent link waits" logged "Loop: permanent link 7001 isn.t dialed while"
ok "and still isn.t dialed" no logged "dialing 7001"
wait $CP
python3 - $LOG/rx.log <<'PY' || fail
import sys
heard = {1: -120.0, 2: -120.0, 3: -120.0}
for line in open(sys.argv[1]):
    p = line.split()
    if p and p[0] == "RX" and int(p[1]) > 2000:
        heard[int(p[2])] = max(heard[int(p[2])], float(p[-1]))
print("  loudest heard:", heard)
ok = heard[2] > -50 and heard[1] < -70 and heard[3] < -70
print("  ok   only 2002 heard the message" if ok else "  FAIL who heard the message")
sys.exit(not ok)
PY

echo "==== A loop that goes away in time"
hub
callers "2:1:links=T2002,2:2:links=T2001,5:1:links=,5:2:links=" 24
at 22
ok "found" logged "Loop: 2002 and 2001 lead to each other"
ok "gone, it stays" logged "Loop: the one with 2002 is gone, it stays"
ok "2002 is still here" here 2002
wait $CP
grep -hoE "Loop: .*" $LOG/node.log | sed 's/^/  log: /'

echo "==== The one that reaches fewer nodes is dropped, though it is the older one"
# (2001 is a node that is also linked to 7005; 2002 is a hub that has 7005 and more)
hub
callers "2:1:links=T7005,3:2:links=T7005/T7006/T7007/T7008" 36
at 34
ok "found, 2001 reaches fewer" logged "Loop: 2001 and 2002 lead to each other \(both reach 7005\)"
ok "2001 is dropped" no here 2001
ok "2002 (the hub) stays" here 2002
wait $CP

echo "==== AMP_LOOP_KEEP: 2001 is kept, so 2002 is dropped"
hub AMP_LOOP_KEEP=2001
callers "2:1:links=T7005,3:2:links=T7005/T7006/T7007/T7008" 36
at 34
ok "logged" logged "loop check keeps 1 node"
ok "found, 2002 is the one" logged "Loop: 2002 and 2001 lead to each other"
ok "2002 is dropped" no here 2002
ok "2001 stays" here 2001
wait $CP
finish
