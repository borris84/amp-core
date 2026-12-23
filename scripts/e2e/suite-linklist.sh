#!/bin/bash
# Link lists (hub): what a node is told that it is connected to ("L" text, every 10 s)
# is the hub's other links and the nodes that they say are linked to them, as app_rpt
# does (not only the hub's own links), each node once, not the node itself and not
# the hub. rpt nodes (and AMI's xstat, for allmon) show all of them too.
#   1001 says: T5001,T5002
#   1002 says: T5001,R6001,T999999 (5001 again, and the hub itself)
#   1003 says nothing
. /e2e/common.sh
export AMP_HTTP_PORT=0 AMP_NET_TEST_BIND_ADDR4=0.0.0.0
SOCK=/tmp/e2e/ll.sock
RX="$W/bin/amp-rx -s $SOCK"
CALLERS=$W/bin/stream-callers-test

start_node $HUB AMP_LOOP_CHECK=OFF AMP_IAX_PORT=4570 AMP_CONTROL_SOCKET=$SOCK

SCRIPT="0:1:talk=off,0:2:talk=off,0:3:talk=off,1:1:links=T5001/T5002,1:2:links=T5001/R6001/T999999,3:1:text=M_5001_0_hello_from_5001"
STREAM_CALLERS_PRINT_LINKS=1 STREAM_CALLERS_ALLOW_END=1 STREAM_CALLERS_SCRIPT="$SCRIPT" \
    $CALLERS 127.0.0.1:4570/999999 26 500,700,900 0.2 > $LOG/rx.log 2>&1 &
CP=$!
sleep 18
echo "---- rpt nodes"
$RX "rpt nodes 999999" | tee $LOG/nodes.log
grep -qx "T1001, T1002, T1003, T5001, T5002, R6001" $LOG/nodes.log \
    && echo "  ok   the links and the nodes behind them (not the hub itself)" || fail
wait $CP

echo "---- what each caller was told last"
grep "^LINKS" $LOG/rx.log | sed 's/^/  /'
# want <call> <nodes, sorted>
want() {
    local got=$(grep "^LINKS $1 " $LOG/rx.log | tail -1 | sed 's/.*\[\(.*\)\].*/\1/' | tr ',' '\n' | sort | paste -sd,)
    [ "$got" = "$2" ] && echo "  ok   $1: $got" || { echo "  FAIL $1: $got (want $2)"; fail; }
}
# 1001 isn't told of its own 5002 (only of 5001, which 1002 has too), or of itself
want 1 "R6001,T1002,T1003,T5001"
want 2 "T1001,T1003,T5001,T5002"
want 3 "R6001,T1001,T1002,T5001,T5002"
grep -q "Text message from 5001: hello from 5001" $LOG/node.log && echo "  ok   a text message is taken" || { echo "  FAIL"; fail; }
finish
