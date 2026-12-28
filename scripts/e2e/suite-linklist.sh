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

echo "==== Link telemetry: 1001 says that a link of its own came up and one went away"
# (T texts; in the script _ is a space and + a comma)
telemetry() {  # name [VAR=value]
    local name=$1; shift
    start_node $HUB AMP_LOOP_CHECK=OFF AMP_IAX_PORT=4570 AMP_CONTROL_SOCKET=$SOCK "$@"
    STREAM_CALLERS_PRINT_TEXT=1 STREAM_CALLERS_ALLOW_END=1 \
        STREAM_CALLERS_SCRIPT="0:1:talk=off,0:2:talk=off,3:1:text=T_5001_CONNECTED+5001+5002,3:1:text=T_5001_CONNECTED+5001+5002,5:1:text=T_5001_REMDISC+5002,6:1:text=T_5001_STATUS+5001+0+T1,8:1:hangup" \
        $CALLERS 127.0.0.1:4570/999999 14 500,700 0.2 > $LOG/$name.log 2>&1
    grep "^TEXT 2 T " $LOG/$name.log | sort | uniq -c | sed 's/^ */  /' | tee $LOG/$name.txt
}
telemetry telemetry AMP_LINK_TELEMETRY=ON
for t in "T 5001 CONNECTED,5001,5002" "T 5001 REMDISC,5002" "T 999999 REMDISC,1001"; do
    grep -qx "  1 TEXT 2 $t" $LOG/telemetry.txt && echo "  ok   1002 heard once: $t" || { echo "  FAIL $t"; fail; }
done
grep -q STATUS $LOG/telemetry.txt && { echo "  FAIL STATUS was passed on"; fail; }
grep -q "^TEXT 1 T 5001" $LOG/telemetry.log && { echo "  FAIL it came back"; fail; }
grep -q "^TEXT 1 T 999999 CONNECTED,999999,1002\|^TEXT 2 T 999999 CONNECTED,999999,1001" $LOG/telemetry.log && echo "  ok   the hub's own link" || { echo "  FAIL the hub's own link"; fail; }
telemetry quiet
[ -s $LOG/quiet.txt ] && { echo "  FAIL off, but sent"; fail; } || echo "  ok   nothing when it is off"

if [ -d /server ]; then
echo "==== amp-server on a core hub: a node connects to a spoke, over the trunk between the hubs"
# amp-server 999996 -> core 999999 <- trunk - spoke 999998 <- 1001. It says which hub.
T=/tmp/e2e/tel; rm -rf $T; mkdir -p $T
cat > $T/spoke-links.json <<JSON
{"links": [{"node": "999999", "mode": "T", "trunk": true, "target": "iax:amptrunk@127.0.0.1:4570/999999,trunk-s3cret"}]}
JSON
cat > $T/server-links.json <<JSON
{"links": [{"node": "999999", "mode": "T", "target": "iax:radio@127.0.0.1:4570/999999,NONE"}]}
JSON
cat > $T/server.json <<JSON
{"node": "999996", "password": "xxx", "iaxPort": "4573", "aslRegUrl": "http://127.0.0.1:9/", "aslStatUrl": "http://127.0.0.1:9/",
 "speechEnable": "1", "speechAnnounce": "network"}
JSON
start_node $HUB AMP_LINK_TELEMETRY=ON AMP_IAX_PORT=4570 AMP_CONTROL_SOCKET=$SOCK AMP_TRUNK_SPOKES=999998 AMP_TRUNK_SECRET=trunk-s3cret \
    AMP_LINKS_FILE=$T/core-links.json
env AMP_LINK_TELEMETRY=ON AMP_IAX_PORT=4571 AMP_NODE0_NUMBER=999998 AMP_CONTROL_SOCKET=$T/spoke.sock AMP_TRUNK_SECRET=trunk-s3cret \
    AMP_LINKS_FILE=$T/spoke-links.json $HUB > $LOG/tel-spoke.log 2>&1 &
SPOKE_PID=$!
(cd $T; AMP_LINKS_FILE=$T/server-links.json exec $W/server-build/amp-server --config $T/server.json --httpport 0 --iaxport 4573 \
    --controlsocket $T/server.sock > $LOG/tel-server.log 2>&1) &
SERVER_PID=$!
linked() { $RX calls | grep -E "^$1 " | grep -vq connecting; }
for i in $(seq 1 40); do linked 999998 && linked 999996 && break; sleep 0.5; done
$RX calls | sed 's/^/  /'
$RX calls | grep -E "^999998 " | grep -q trunk && linked 999996 && echo "  ok   the trunk and amp-server are up" || { echo "  FAIL not up"; fail; }
# (what a link leads to when it comes up isn't said: 10 s after its first list)
sleep 24
STREAM_CALLERS_ALLOW_END=1 STREAM_CALLERS_SCRIPT="0:1:talk=off,18:1:hangup" $CALLERS 127.0.0.1:4571/999998 20 500 0.2 > $LOG/tel-caller.log 2>&1
# (each hub's list comes every 10 s, and a node has to be missing for 10 s)
for i in $(seq 1 45); do grep -q "Node 1 0 0 1 disconnected" $LOG/tel-server.log && break; sleep 1; done
grep -E "connected (to|from|behind)|disconnected" $LOG/tel-server.log | sed 's/^/  /'
grep -q "Node 1 0 0 1 connected to node 9 9 9 9 9 8\." $LOG/tel-server.log && echo "  ok   1001 connected to the spoke" || { echo "  FAIL which node it connected to"; fail; }
grep -q "Node 1 0 0 1 disconnected from node 9 9 9 9 9 8\." $LOG/tel-server.log && echo "  ok   and disconnected from it" || { echo "  FAIL which node it disconnected from"; fail; }
kill $SPOKE_PID $SERVER_PID 2>/dev/null
fi
finish
