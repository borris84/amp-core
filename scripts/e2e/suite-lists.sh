#!/bin/bash
# Allow/deny lists (hub), set up like a core that only takes listed nodes but any app user:
# AMP_NODE_POLICY=allowlist, AMP_APP_POLICY=open. Nodes call as 1001, 1002; the app
# (through the app authentication stub) is N0CALL.
. /e2e/common.sh
export AMP_HTTP_PORT=0 AMP_NET_TEST_BIND_ADDR4=0.0.0.0
SOCK=/tmp/e2e/lists.sock
RX="$W/bin/amp-rx -s $SOCK"
CALLERS=$W/bin/stream-callers-test
LISTS=/tmp/e2e/lists.json
APP="iax:allstar-public@127.0.0.1:4569/999999,allstar"
mkdir -p /tmp/e2e
rm -f $LISTS
start_appauth_stub
start_node $HUB AMP_IAX_PORT=4569 AMP_CONTROL_SOCKET=$SOCK AMP_LISTS_FILE=$LISTS \
    AMP_NODE_POLICY=allowlist AMP_APP_POLICY=open \
    AMP_IAX_APPAUTH=ON AMP_APPAUTH_URL=http://127.0.0.1:8099/validate
grep -o "nodes allowlist, apps open.*" $LOG/node.log | head -1 | sed 's/^/  log: /'
PB=4620
nodes() {  # seconds: two node calls (1001, 1002); UP = the ones that were let in
    # (judged from the hub's log of this round: earlier calls don't hang up)
    PB=$((PB + 20))
    local before=$(wc -l < $LOG/node.log)
    STREAM_CALLERS_PORT_BASE=$PB STREAM_CALLERS_SILENT=1 STREAM_CALLERS_ALLOW_END=1 \
        $CALLERS 127.0.0.1:4569/999999 $1 500,700 0.2 > $LOG/callers.log 2>&1
    sleep 1
    UP=""
    for n in 1001 1002; do
        tail -n +$((before + 1)) $LOG/node.log | grep -q "refused: node $n " || UP="$UP$n "
    done
}
app() {  # -> 0 if the app call is answered
    $CALL "$APP" answer > $LOG/app.log 2>&1
}

echo "==== Nodes: allowlist only (empty: nobody)"
nodes 4
[ -z "$UP" ] && echo "  ok   1001 and 1002 are refused" || { echo "  FAIL up: $UP"; fail; }
grep -o "refused: node 1001 isn't on the allowlist" $LOG/node.log | head -1 | sed 's/^/  log: /'
echo "---- 1001 on the allowlist (ASL3's command, as allmon3 sends it)"
$RX 'database put allowlist/999999 1001 "a spoke"'
$RX "database show allowlist/999999"
nodes 4
[ "$UP" = "1001 " ] && echo "  ok   1001 is let in, 1002 isn't" || { echo "  FAIL up: $UP"; fail; }

echo "==== Apps: open"
app && echo "  ok   N0CALL is let in" || { echo "  FAIL"; tail -3 $LOG/app.log; fail; }
echo "---- N0CALL on the denylist"
$RX 'database put denylist/999999 N0CALL "testing"'
app && { echo "  FAIL let in"; fail; } || echo "  ok   N0CALL is refused"
grep -o "refused: user N0CALL is on the denylist" $LOG/node.log | head -1 | sed 's/^/  log: /'
$RX "database del denylist/999999 n0call"
app && echo "  ok   and let in again once off it (call signs: any case)" || { echo "  FAIL"; fail; }

echo "==== The denylist wins over the allowlist"
$RX "database put denylist/999999 1001"
nodes 4
[ "$UP" != "${UP#*1001}" ] && { echo "  FAIL up: $UP"; fail; } || echo "  ok   1001 is refused"
grep -o "refused: node 1001 is on the denylist" $LOG/node.log | head -1 | sed 's/^/  log: /'
echo "---- and our own links to a node on it are refused"
$RX "database put denylist/999999 1999 abuse"
$RX "rpt cmd 999999 ilink 3 1999" | tee $LOG/out.log
grep -q "on the denylist" $LOG/out.log && echo "  ok   refused" || { echo "  FAIL"; fail; }

echo "==== The file, written by hand, is read again"
cat > $LISTS <<JSON
{"allowlist": {"1002": "hand written"}, "denylist": {}}
JSON
sleep 2.5
$RX lists | tee $LOG/out.log
grep -q "allowlist (1): 1002" $LOG/out.log && echo "  ok   read again" || { echo "  FAIL"; fail; }
nodes 4
[ "$UP" = "1002 " ] && echo "  ok   now 1002 is let in, 1001 isn't" || { echo "  FAIL up: $UP"; fail; }

echo "==== A connected node is dropped when the lists stop letting it in"
$RX "database put allowlist/999999 1001 t" > /dev/null
PB=$((PB + 20))
STREAM_CALLERS_PORT_BASE=$PB STREAM_CALLERS_SILENT=1 STREAM_CALLERS_ALLOW_END=1 \
    $CALLERS 127.0.0.1:4569/999999 12 500,700 0.2 > $LOG/callers.log 2>&1 &
CP=$!
for i in $(seq 1 60); do grep -q "All calls up" $LOG/callers.log && break; sleep 0.2; done
up() { $RX calls | grep -qE "^$1 "; }
up 1001 && up 1002 && echo "  ok   1001 and 1002 are connected" || { echo "  FAIL"; $RX calls; fail; }
BEFORE=$(wc -l < $LOG/node.log)
$RX "database put denylist/999999 1001 enough" > /dev/null
sleep 2.5
! up 1001 && up 1002 && echo "  ok   1001 put on the denylist: dropped (1002 stays)" || { echo "  FAIL"; $RX calls; fail; }
grep -o "Lists: 1001 dropped: node 1001 is on the denylist" $LOG/node.log | head -1 | sed 's/^/  log: /'
$RX "database del allowlist/999999 1002" > /dev/null
sleep 2.5
! up 1002 && echo "  ok   1002 taken off the allowlist (the policy is allowlist): dropped" || { echo "  FAIL"; $RX calls; fail; }
grep -o "Lists: 1002 dropped: node 1002 isn't on the allowlist" $LOG/node.log | head -1 | sed 's/^/  log: /'
[ $(tail -n +$((BEFORE + 1)) $LOG/node.log | grep -c "Lists: 1001 dropped") = 1 ] && echo "  ok   dropped once" || { echo "  FAIL"; tail -n +$((BEFORE + 1)) $LOG/node.log | grep "Lists:"; fail; }
wait $CP

echo "==== Not changed through a socket that anyone can write to"
stop_node
rm -f $SOCK
start_node $HUB AMP_IAX_PORT=4569 AMP_CONTROL_SOCKET=$SOCK AMP_LISTS_FILE=$LISTS AMP_CONTROL_SOCKET_MODE=666
$RX "database put allowlist/999999 1001 x" | grep -q "can't be changed" && echo "  ok   refused" || { echo "  FAIL"; fail; }
$RX "database show allowlist/999999" | grep -q "1 results found" && echo "  ok   but can be looked at" || { echo "  FAIL"; fail; }
finish
