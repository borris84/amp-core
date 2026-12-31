#!/bin/bash
# Emphasis correction of chosen nodes (hub). Call 1 sends a 3 kHz tone, then (another run) a 300 Hz one, 
# and call 2 listens: as it is, with de-emphasis for call 1's node, with pre-emphasis, and with it
# for another node only. It is set from the control socket while the hub runs, and kept in a file.
. /e2e/common.sh
export AMP_IAX_PORT=4570 AMP_HTTP_PORT=0 AMP_NET_TEST_BIND_ADDR4=0.0.0.0
SOCK=/tmp/e2e/emphasis.sock
FILE=/tmp/e2e/emphasis.json
RX="$W/bin/amp-rx -s $SOCK"
mkdir -p /tmp/e2e
rm -f $SOCK $FILE
ok() { echo "  ok   $1"; }
bad() { echo "  FAIL $1"; fail; }

start_node $HUB AMP_CONTROL_SOCKET=$SOCK AMP_EMPHASIS_FILE=$FILE AMP_CODEC_SLIN48=ON
[ "$($RX emphasis)" = "No node has its emphasis corrected." ] && ok "nobody has it at first" || bad "$($RX emphasis)"
# $1: Hz, $2 and $3: what de-emphasis and pre-emphasis do to it, in dB
run() {
    echo "---- $1 Hz"
    $RX "emphasis 1001 off" > /dev/null; $RX "emphasis 1002 off" > /dev/null
    STREAM_CALLERS_CODEC=slin48 STREAM_CALLERS_RX_BUCKET_MS=100 STREAM_CALLERS_SCRIPT="0:1:talk=off,0:2:talk=off,0:3:talk=off,2:1:talk=on,4:1:talk=off,6:1:talk=on,8:1:talk=off,10:1:talk=on,12:1:talk=off,14:1:talk=on,16:1:talk=off" \
        $W/bin/stream-callers-test 127.0.0.1:4570/999999 18 $1,700,900 0.1 > $LOG/callers.log 2>&1 &
    CP=$!
    for i in $(seq 1 60); do grep -q "All calls up" $LOG/callers.log && break; sleep 0.5; done
    # (in the middle of a transmission: it is for the next one)
    sleep 3
    $RX "emphasis 1001 deemph"; sleep 4
    $RX "emphasis 1001 preemph"; sleep 4
    $RX "emphasis 1001 off"; $RX "emphasis 1002 deemph"
    wait $CP
    python3 - $LOG/callers.log $2 $3 <<'PY' || fail
import sys
rx = {}
for line in open(sys.argv[1]):
    p = line.split()
    if p and p[0] == "RX" and int(p[2]) == 2: rx[int(p[1])] = float(p[3])
def level(a, b):
    v = [x for t, x in rx.items() if a * 1000 <= t < b * 1000]
    return sum(v) / len(v) if v else -99
plain, de, pre, other = level(3.3, 3.8), level(7, 7.7), level(11, 11.7), level(15, 15.7)
print("the tone: %.1f dB as it is, %+.1f with de-emphasis, %+.1f with pre-emphasis, %+.1f with it for another node" % 
    (plain, de - plain, pre - plain, other - plain))
good = plain > -40 and abs(de - plain - float(sys.argv[2])) < 0.5 and abs(pre - plain - float(sys.argv[3])) < 0.5 and abs(other - plain) < 0.3
print("  ok   the right curve, and only for the node that has it" if good else "  FAIL")
sys.exit(0 if good else 1)
PY
}
run 3000 -9.1 9.1
run 300 7.9 -7.9
grep -q '"1002": "deemph"' $FILE && ! grep -q 1001 $FILE && ok "kept in the file" || bad "file: $(cat $FILE)"
stop_node

echo "---- after a restart, and edited by hand"
rm -f $SOCK
start_node $HUB AMP_CONTROL_SOCKET=$SOCK AMP_EMPHASIS_FILE=$FILE
[ "$($RX "emphasis 1002")" = "Node 1002: de-emphasis" ] && ok "still there" || bad "$($RX "emphasis 1002")"
grep -q "emphasis correction for 1 node" $LOG/node.log && ok "in the log" || bad "not in the log"
sleep 1.2
echo '{ "emphasis": { "1001": "deemph", "W1AW": "preemph" } }' > $FILE
sleep 3
$RX emphasis
$RX emphasis | grep -q W1AW && ok "read again by itself" || bad "not read again"
finish
