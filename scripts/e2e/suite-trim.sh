#!/bin/bash
# The squelch trim of a node (hub): how much of the end of its transmissions is cut off.
# Call 1 sends 3.5 s of a 500 Hz tone and then 0.5 s of 900 Hz, standing in for a squelch
# tail, and call 2 listens. The trim is set from the control socket between the bursts,
# so that it changes while the hub runs, and it is kept in a file that is read again 
# when the hub is restarted.
. /e2e/common.sh
export AMP_IAX_PORT=4570 AMP_HTTP_PORT=0 AMP_NET_TEST_BIND_ADDR4=0.0.0.0
SOCK=/tmp/e2e/trim.sock
FILE=/tmp/e2e/trim.json
RX="$W/bin/amp-rx -s $SOCK"
CALLERS=$W/bin/stream-callers-test
mkdir -p /tmp/e2e
rm -f $SOCK $FILE

burst() {  # start second: the script for one burst (call 1)
    local t=$1
    echo "$t:1:talk=on,$(echo "$t + 3.5" | bc):1:freq=900,$(echo "$t + 4" | bc):1:talk=off,$(echo "$t + 4.5" | bc):1:freq=500"
}
callers() {  # script, hold seconds
    STREAM_CALLERS_RX_BUCKET_MS=100 STREAM_CALLERS_SCRIPT="0:1:talk=off,0:2:talk=off,0:3:talk=off,$1" \
        $CALLERS 127.0.0.1:4570/999999 $2 500,700,900 0.2 > $LOG/callers.log 2>&1 &
    CP=$!
    for i in $(seq 1 60); do grep -q "All calls up" $LOG/callers.log && break; sleep 0.5; done
}

echo "==== 1. A trim set while the hub runs: none, 300 ms and 500 ms on three bursts"
start_node $HUB AMP_CONTROL_SOCKET=$SOCK AMP_SQUELCH_TRIM_FILE=$FILE
$RX "squelch trim"
callers "$(burst 4),$(burst 14),$(burst 24)" 34
sleep 9.5
$RX "squelch trim 1001 300"
sleep 10
$RX "squelch trim 1001 500"
$RX "squelch trim"
wait $CP
OUT=$(python3 /e2e/trim-check.py $LOG/callers.log 0,300,500); echo "$OUT" | grep -v "^LAT"; echo "$OUT" | tail -1 | grep -q PASS || fail
LAT0=$(echo "$OUT" | sed -n 's/^LAT //p')
echo "---- kept in the file"
cat $FILE
grep -q '"1001": 500' $FILE && echo "  ok   1001 is 500 ms in the file" || { echo "  FAIL"; fail; }
stop_node

echo "==== 2. After a restart the trim is still there, from the first transmission"
start_node $HUB AMP_CONTROL_SOCKET=$SOCK AMP_SQUELCH_TRIM_FILE=$FILE
grep "Squelch trim for" $LOG/node.log | head -1
$RX "squelch trim 1001" | tee $LOG/show.log
grep -q "500 ms" $LOG/show.log && echo "  ok   500 ms" || { echo "  FAIL"; fail; }
callers "$(burst 4)" 14
wait $CP
python3 /e2e/trim-check.py $LOG/callers.log 500 $LAT0 | grep -v "^LAT" ; python3 /e2e/trim-check.py $LOG/callers.log 500 $LAT0 > /dev/null || fail
echo "---- taking it away"
$RX "squelch trim 1001 off"
$RX "squelch trim"
grep -q '"trims": {}' $FILE && echo "  ok   the file has none" || { echo "  FAIL file: $(cat $FILE)"; fail; }
$RX "squelch trim 2000 120" ; $RX "squelch trim 1001 lots"; $RX "squelch trim 1001 2500"; $RX "squelch trim 'bad node' 5"
stop_node

echo "==== 3. The file edited by hand, with several nodes, while the hub runs"
rm -f $SOCK
cat > $FILE <<JSON
{ "trims": { "1001": 300, "1002": 150, "W1AW": 400 } }
JSON
start_node $HUB AMP_CONTROL_SOCKET=$SOCK AMP_SQUELCH_TRIM_FILE=$FILE
echo "---- read when the hub starts"
$RX "squelch trim" | tee $LOG/show.log
grep -q "1001 .*300 ms" $LOG/show.log && grep -q "1002 .*150 ms" $LOG/show.log && grep -q "W1AW .*400 ms" $LOG/show.log && grep -q "3 nodes" $LOG/show.log \
    && echo "  ok   all three" || { echo "  FAIL"; fail; }
echo "---- changed while it runs: picked up by itself"
sleep 1.2
cat > $FILE <<JSON
{ "trims": { "1001": 220, "2000": 500 } }
JSON
sleep 3
$RX "squelch trim" | tee $LOG/show.log
grep -q "1001 .*220 ms" $LOG/show.log && grep -q "2000 .*500 ms" $LOG/show.log && grep -q "2 nodes" $LOG/show.log \
    && echo "  ok   the new trims" || { echo "  FAIL"; fail; }
grep -q "Squelch trim read again from its file (2 node" $LOG/node.log && echo "  ok   logged" || { echo "  FAIL not logged"; fail; }
echo "---- a mistake: the trims that work stay, and it's said once"
cat > $FILE <<JSON
{ "trims": { "1001": 220, "2000": 
JSON
sleep 3.5
$RX "squelch trim" | tee $LOG/show.log
grep -q "1001 .*220 ms" $LOG/show.log && grep -q "2 nodes" $LOG/show.log && echo "  ok   unchanged" || { echo "  FAIL"; fail; }
N=$(grep -c "Squelch trim file not used" $LOG/node.log)
[ "$N" = "1" ] && echo "  ok   reported once" || { echo "  FAIL reported $N times"; fail; }
grep "Squelch trim file not used" $LOG/node.log | head -1 | cut -c1-150
echo "---- the reload command"
cat > $FILE <<JSON
{ "trims": { "1002": 90 } }
JSON
$RX "squelch trim reload" | tee $LOG/show.log
grep -q "1 node" $LOG/show.log && echo "  ok   reloaded" || { echo "  FAIL"; fail; }
[ "$($RX "squelch trim 1002")" = "Node 1002: 90 ms" ] && echo "  ok   1002 is 90 ms" || { echo "  FAIL"; fail; }
echo "nope" > $FILE
$RX "squelch trim reload"
[ "$($RX "squelch trim 1002")" = "Node 1002: 90 ms" ] && echo "  ok   a bad file leaves it as it was" || { echo "  FAIL"; fail; }
echo "---- our own change isn't read back, and the nodes that were typed in are kept"
cat > $FILE <<JSON
{ "trims": { "1002": 90, "1003": 45 } }
JSON
sleep 2.5
$RX "squelch trim 2000 70"
sleep 2.5
grep -c "read again from its file" $LOG/node.log | sed 's/^/  times it was read again: /'
python3 -c "
import json,sys
t=json.load(open('$FILE'))['trims']
ok = t=={'1002':90,'1003':45,'2000':70}
print('  ok   the file has all three' if ok else '  FAIL %s' % t)
sys.exit(0 if ok else 1)" || fail
stop_node

echo "==== 4. On a socket that anybody can write to the trims can be seen but not changed"
rm -f $SOCK
start_node $HUB AMP_CONTROL_SOCKET=$SOCK AMP_SQUELCH_TRIM_FILE=$FILE AMP_CONTROL_SOCKET_MODE=666
$RX "squelch trim"
$RX "squelch trim 1001 300" | tee $LOG/refused.log
grep -q "can't be changed" $LOG/refused.log && echo "  ok   refused" || { echo "  FAIL"; fail; }
[ "$($RX "squelch trim 1001")" = "Node 1001: no trim" ] && echo "  ok   and nothing changed" || { echo "  FAIL"; fail; }
finish
