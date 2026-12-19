#!/bin/bash
# Private nodes, a node's own authentication mode, and back door numbers (hub A, 4570,
# callers have to be registered: AMP_IAX_AUTHMODE=REQUIRED; no DNS here, so only the
# private node table and the open node let anyone in).
#   999999  the main node, back door number 1666
#   999997  AMP_NODE1_AUTHMODE=OPEN: takes unregistered nodes
#   999996  required like the main node (the hub's own link to it must still work)
# Hub B (4571, 999998) is dialed by its number through the private node table.
. /e2e/common.sh
export AMP_HTTP_PORT=0 AMP_NET_TEST_BIND_ADDR4=0.0.0.0
SA=/tmp/e2e/priv-a.sock
SB=/tmp/e2e/priv-b.sock
RA="$W/bin/amp-rx -s $SA"
RB="$W/bin/amp-rx -s $SB"
CALLERS=$W/bin/stream-callers-test
PRIV=/tmp/e2e/private-nodes.json
mkdir -p /tmp/e2e
rm -f /tmp/e2e/priv-links*.json
cat > $PRIV <<JSON
{"nodes": {"1001": "radio@127.0.0.1/1001,NONE", "1002": "radio@192.0.2.1/1002,NONE",
           "2001": "radio@127.0.0.1/2001,NONE", "2002": "radio@127.0.0.1/2002,NONE",
           "2003": "radio@127.0.0.1/2003,NONE", "2004": "radio@127.0.0.1/2004,NONE"}}
JSON

env AMP_IAX_PORT=4571 AMP_NODE0_NUMBER=999998 AMP_CONTROL_SOCKET=$SB \
    AMP_LINKS_FILE=/tmp/e2e/priv-links-b.json $HUB > $LOG/hub-b.log 2>&1 &
B_PID=$!
start_node $HUB AMP_IAX_AUTHMODE=REQUIRED AMP_IAX_PORT=4570 AMP_CONTROL_SOCKET=$SA \
    AMP_LINKS_FILE=/tmp/e2e/priv-links.json AMP_PRIVATE_NODES_FILE=$PRIV \
    AMP_NODE1_NUMBER=999997 AMP_NODE1_AUTHMODE=OPEN AMP_NODE2_NUMBER=999996 \
    AMP_BACKDOOR_NODES=1666 AMP_GREETING="Welcome" \
    AMP_BRIDGE_CHECK=ON AMP_BRIDGE_WARNING='Attention. You are bridging.' AMP_BRIDGE_GRACE_SEC=60 AMP_ASTDB_URL=OFF AMP_ASTDB_FILE=/tmp/e2e/none.txt
grep -oE "[0-9]+ private node.*|back door number.*|authentication OPEN" $LOG/node.log | sed 's/^/  log: /'
calls_of() { $RA "node $1 calls" | grep -oE "^[0-9]+ +[a-z]+" | awk '$2 != "connecting" {print $1}' | tr "\n" " "; }

echo "==== Private nodes let in from their host, the others refused"
STREAM_CALLERS_PORT_BASE=4620 STREAM_CALLERS_SILENT=1 STREAM_CALLERS_ALLOW_END=1 \
    $CALLERS 127.0.0.1:4570/999999 6 500,700,900 0.2 > $LOG/c1.log 2>&1 &
P1=$!
STREAM_CALLERS_PORT_BASE=4640 STREAM_CALLERS_FIRST=1003 STREAM_CALLERS_SILENT=1 STREAM_CALLERS_ALLOW_END=1 \
    $CALLERS 127.0.0.1:4570/999997 6 500 0.2 > $LOG/c2.log 2>&1 &
P2=$!
sleep 4
$RA "private" | sed 's/^/  /'
C=$(calls_of 999999); echo "  999999: $C"
[ "$C" = "1001 " ] && echo "  ok   1001 (private, from its host) is in; 1002 and 1003 aren't" || { echo "  FAIL"; fail; }
grep -q "Call from private node 1002 rejected: 127.0.0.1 isn't its address" $LOG/node.log \
    && echo "  ok   1002 refused: not from its host" || { echo "  FAIL"; fail; }
C=$(calls_of 999997); echo "  999997: $C"
[ "$C" = "1003 " ] && echo "  ok   1003 (not private) is in on 999997 (AUTHMODE=OPEN)" || { echo "  FAIL"; fail; }
wait $P1 $P2

echo "==== Calling a private node by its number; the hub's own nodes link (required)"
$RA "private put 999998 radio@127.0.0.1:4571/999998,NONE"
$RA "rpt cmd 999999 ilink 3 999998" > /dev/null
$RA "rpt cmd 999999 ilink 3 999996" > /dev/null
sleep 4
$RB "calls" | grep -q "^999999 " && echo "  ok   999998 (hub B) has 999999 linked" || { echo "  FAIL"; $RB calls; fail; }
$RA "node 999996 calls" | grep -q "^999999 " && echo "  ok   999996 took the link from 999999 (the hub's own node)" \
    || { echo "  FAIL"; $RA "node 999996 calls"; fail; }
grep -q '"999998": "iax:radio@127.0.0.1:4571/999998,NONE"' $PRIV && echo "  ok   saved to the file" || { echo "  FAIL"; cat $PRIV; fail; }

echo "==== Back door number 1666"
BEFORE=$(wc -l < $LOG/node.log)
# 2001 and 2002 call 999999 itself; 2003 and 2004 call 1666. 2001 talks 3-6 s, 2003
# talks 8-11 s. 2001 and 2003 say they bring other nodes in (links=): only 2001 is warned.
STREAM_CALLERS_PORT_BASE=4660 STREAM_CALLERS_FIRST=2001 STREAM_CALLERS_PRINT_LINKS=1 \
    STREAM_CALLERS_RX_BUCKET_MS=500 STREAM_CALLERS_ALLOW_END=1 \
    STREAM_CALLERS_SCRIPT="0:1:talk=off,0:2:talk=off,3:1:talk=on,6:1:talk=off,2:1:links=T5001" \
    $CALLERS 127.0.0.1:4570/999999 16 500,700 0.2 > $LOG/front.log 2>&1 &
P1=$!
STREAM_CALLERS_PORT_BASE=4680 STREAM_CALLERS_FIRST=2003 STREAM_CALLERS_PRINT_LINKS=1 \
    STREAM_CALLERS_RX_BUCKET_MS=500 STREAM_CALLERS_ALLOW_END=1 \
    STREAM_CALLERS_SCRIPT="0:1:talk=off,0:2:talk=off,8:1:talk=on,11:1:talk=off,2:1:links=T5002" \
    $CALLERS 127.0.0.1:4570/1666 16 700,500 0.2 > $LOG/back.log 2>&1 &
P2=$!
sleep 14
C=$(calls_of 999999); echo "  999999: $C"
echo "$C" | grep -q "2001" && echo "$C" | grep -q "2003" && echo "$C" | grep -q "2004" \
    && echo "  ok   2003 and 2004 (through 1666) are 999999's links, like 2001" || { echo "  FAIL"; fail; }
wait $P1 $P2
grep "^LINKS 1" $LOG/front.log | tail -1 | sed 's/^/  2001 is told: /'
grep "^LINKS 1" $LOG/back.log | tail -1 | sed 's/^/  2003 is told: /'
L=$(grep "^LINKS 1" $LOG/front.log | tail -1)
echo "$L" | grep -q "T2003" && echo "$L" | grep -q "T2004" \
    && echo "  ok   999999's own links are told of 2003 and 2004" || { echo "  FAIL"; fail; }
L=$(grep "^LINKS 1" $LOG/back.log | tail -1)
[ "$L" = "LINKS 1 [T2004]" ] && echo "  ok   2003 is told only of 2004 (the other on 1666)" || { echo "  FAIL $L"; fail; }
grep -q "Bridging: 2001 is bringing" $LOG/node.log && echo "  ok   2001 (direct) is checked for bridging" || { echo "  FAIL"; fail; }
grep -q "Bridging: 2003" $LOG/node.log && { echo "  FAIL 2003 was checked"; fail; } || echo "  ok   2003 (back door) isn't"
grep -q "Bridging: 999999" $LOG/node.log && { echo "  FAIL"; fail; } || echo "  ok   nor is 999999's link to 999996 (the hub's own node)"
# Four calls came in (2001, 2002 to 999999; 2003, 2004 to 1666): two greetings
G=$(tail -n +$((BEFORE + 1)) $LOG/node.log | grep -c 'TTS request: "Welcome"')
[ "$G" = "2" ] && echo "  ok   2001 and 2002 are greeted, 2003 and 2004 (back door) aren't: no telemetry" \
    || { echo "  FAIL $G greetings"; fail; }

python3 - $LOG/front.log $LOG/back.log <<'PY' || fail
import sys
def rx(path, cols):
    r = {}
    for line in open(path):
        p = line.split()
        if p and p[0] == "RX" and p[2] == "1":
            r[int(p[1]) / 1000.0] = dict(zip(cols + ["all"], map(float, p[3:])))
    return r
front, back = rx(sys.argv[1], [500, 700]), rx(sys.argv[2], [700, 500])
def level(r, k, t0, t1):
    v = [x[k] for t, x in r.items() if t0 <= t < t1]
    return max(v) if v else -120.0
failed = False
def check(ok, msg):
    global failed
    print(("  ok   " if ok else "  FAIL ") + msg); failed |= not ok
l = level(back, 500, 3.5, 6);   check(l > -30, "2003 (back door) hears 2001 (%.0f dB)" % l)
l = level(front, 700, 8.5, 11); check(l > -30, "2001 hears 2003 (%.0f dB)" % l)
sys.exit(1 if failed else 0)
PY
kill $B_PID 2>/dev/null
finish
