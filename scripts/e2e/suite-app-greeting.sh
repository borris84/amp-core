#!/bin/bash
# The sound file played to app callers after a delay (amp-hub), or words (the words
# for a caller who is alone, if there are some).
. /e2e/common.sh
start_appauth_stub
$CALL --write-tone-wav $LOG/greet.wav 1.5
APP="iax:allstar-public@127.0.0.1:4569/999999,allstar"
APPENV="AMP_IAX_PORT=4569 AMP_IAX_APPAUTH=ON AMP_APPAUTH_URL=http://127.0.0.1:8099/validate"
check() {  # delayMs
    $CALL "$APP" app-greeting $1 1500 > $LOG/ct.log 2>&1 || fail
    sed -n '/^-----/,$p' $LOG/ct.log | grep -E "^(Greeting|PASS|FAIL)"
    sleep 1
}
echo "---- default delay (3000 ms)"
start_node $HUB $APPENV AMP_APP_GREETING_FILE=$LOG/greet.wav
check 3000
echo "---- AMP_APP_GREETING_DELAY_MS=1000"
start_node $HUB $APPENV AMP_APP_GREETING_FILE=$LOG/greet.wav AMP_APP_GREETING_DELAY_MS=1000
check 1000
echo "---- a node call gets no greeting and normal audio"
$CALL "iax:radio@127.0.0.1:4569/999999,none" ulaw 0 4 > $LOG/ct.log 2>&1 || fail
grep -E "^(PASS|FAIL)" $LOG/ct.log
echo "---- no sound file: words, filled in when spoken (a node is connected too: 2 connections)"
start_node $HUB $APPENV AMP_APP_GREETING_DELAY_MS=2000 \
    AMP_APP_GREETING_TEXT='Hello $callsign, this is node $node. There are $links connected.'
$CALL "iax:radio@127.0.0.1:4569/999999,none" ulaw 0 12 > $LOG/ct-node.log 2>&1 &
CN=$!
sleep 2
$CALL "$APP" app-greeting 2000 1500 > $LOG/ct.log 2>&1
START=$(sed -n 's/^Greeting started \(-*[0-9]*\) ms.*/\1/p' $LOG/ct.log)
echo "  spoken greeting started $START ms after the app call came up"
[ -n "$START" ] && [ "$START" -ge 1800 ] && [ "$START" -le 3200 ] && echo "  ok   after the delay" || { echo "  FAIL"; fail; }
grep "App greeting to" $LOG/node.log | sed 's/^.*App greeting/  log: App greeting/'
grep -q "this is node 9 9 9 9 9 9. There are 2 connected." $LOG/node.log && echo "  ok   \$node and \$links filled in" || { echo "  FAIL"; fail; }
grep -qE "App greeting to [A-Z0-9]+: Hello [A-Z0-9]+," $LOG/node.log && echo "  ok   \$callsign filled in" || { echo "  FAIL"; fail; }
wait $CN
echo "---- the words for a caller who is alone (AMP_APP_GREETING_TEXT_ALONE)"
# 999998 is another node of this hub, linked to 999999 (as EchoLink's node is): the link
# isn't a connection of its own, the stations on 999998 are counted instead
SOCK=/tmp/e2e/greet.sock
rm -f /tmp/e2e/greet-links.json
start_node $HUB $APPENV AMP_APP_GREETING_DELAY_MS=1000 AMP_CONTROL_SOCKET=$SOCK \
    AMP_LINKS_FILE=/tmp/e2e/greet-links.json AMP_NODE1_NUMBER=999998 \
    AMP_APP_GREETING_TEXT='This is node $node. There are $links connected.' \
    AMP_APP_GREETING_TEXT_ALONE='This is node $node. You are the only one connected.'
$W/bin/amp-rx -s $SOCK "rpt cmd 999999 ilink 13 999998" > /dev/null
for i in $(seq 1 50); do $W/bin/amp-rx -s $SOCK "node 999999 calls" | grep -q "^999998 " && break; sleep 0.2; done
$CALL "$APP" app-greeting 1000 1500 > $LOG/ct.log 2>&1
sleep 1
grep "App greeting to" $LOG/node.log | sed 's/^.*App greeting/  log: App greeting/'
grep -q "App greeting to [A-Z0-9]*: This is node 9 9 9 9 9 9. You are the only one connected." $LOG/node.log \
    && echo "  ok   alone (the link to 999998 with nobody on it doesn't count): the words for that" || { echo "  FAIL"; fail; }
STREAM_CALLERS_ALLOW_END=1 STREAM_CALLERS_SCRIPT="0:1:talk=off" \
    $W/bin/stream-callers-test 127.0.0.1:4569/999998 8 500 0.2 > $LOG/ct-node.log 2>&1 &
CN=$!
for i in $(seq 1 50); do grep -q "All calls up" $LOG/ct-node.log && break; sleep 0.2; done
$CALL "$APP" app-greeting 1000 1500 > $LOG/ct.log 2>&1
sleep 1
grep "App greeting to" $LOG/node.log | tail -1 | sed 's/^.*App greeting/  log: App greeting/'
grep "App greeting to" $LOG/node.log | tail -1 | grep -q "There are 2 connected." \
    && echo "  ok   with a caller on the linked node: 2 (that caller and this one, not the link)" || { echo "  FAIL"; fail; }
wait $CN
echo "---- \$alinks: the nodes behind the links too (each once, not this node)"
# 1001 says it has 5001 and 5002, 1002 says 5001, 6001 and this node: $links is 3 (the two
# nodes and the app caller), $alinks 6 (and 5001, 5002, 6001)
start_node $HUB $APPENV AMP_APP_GREETING_DELAY_MS=1000 \
    AMP_APP_GREETING_TEXT='There are $links connected, $alinks in all.'
STREAM_CALLERS_PORT_BASE=4700 STREAM_CALLERS_ALLOW_END=1 \
    STREAM_CALLERS_SCRIPT="0:1:talk=off,0:2:talk=off,1:1:links=T5001/T5002,1:2:links=T5001/R6001/T999999" \
    $W/bin/stream-callers-test 127.0.0.1:4569/999999 10 500,700 0.2 > $LOG/ct-nodes.log 2>&1 &
CN=$!
for i in $(seq 1 50); do grep -q "All calls up" $LOG/ct-nodes.log && break; sleep 0.2; done
sleep 2
$CALL "$APP" app-greeting 1000 1500 > $LOG/ct.log 2>&1
sleep 1
grep "App greeting to" $LOG/node.log | tail -1 | sed 's/^.*App greeting/  log: App greeting/'
grep "App greeting to" $LOG/node.log | tail -1 | grep -q "There are 3 connected, 6 in all." \
    && echo "  ok   \$links 3, \$alinks 6" || { echo "  FAIL"; fail; }
wait $CN
echo "---- missing file is reported, the hub still runs"
start_node $HUB $APPENV AMP_APP_GREETING_FILE=$LOG/nope.wav
grep -q "Unable to load app greeting" $LOG/node.log && echo "reported" || { echo "NOT reported"; fail; }
finish
