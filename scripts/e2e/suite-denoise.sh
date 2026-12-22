#!/bin/bash
# Noise reduction of chosen nodes (hub). Call 1 sends a 10 kHz tone three times and call 2
# listens: as it is, with noise reduction for call 1's node, and with it for another node 
# only. (It takes out all of that tone, every time. How much it does
# to noise without a voice varies.) It is set from the
# control socket while the hub runs, and kept in a file.
. /e2e/common.sh
export AMP_IAX_PORT=4570 AMP_HTTP_PORT=0 AMP_NET_TEST_BIND_ADDR4=0.0.0.0
SOCK=/tmp/e2e/denoise.sock
FILE=/tmp/e2e/denoise.json
RX="$W/bin/amp-rx -s $SOCK"
mkdir -p /tmp/e2e
rm -f $SOCK $FILE
ok() { echo "  ok   $1"; }
bad() { echo "  FAIL $1"; fail; }

start_node $HUB AMP_CONTROL_SOCKET=$SOCK AMP_DENOISE_FILE=$FILE AMP_CODEC_SLIN48=ON
[ "$($RX denoise)" = "No node has noise reduction." ] && ok "nobody has it at first" || bad "$($RX denoise)"
STREAM_CALLERS_CODEC=slin48 STREAM_CALLERS_RX_BUCKET_MS=100 STREAM_CALLERS_SCRIPT="0:1:talk=off,0:2:talk=off,0:3:talk=off,4:1:talk=on,8:1:talk=off,12:1:talk=on,16:1:talk=off,20:1:talk=on,24:1:talk=off" \
    $W/bin/stream-callers-test 127.0.0.1:4570/999999 28 10000,700,900 0.2 > $LOG/callers.log 2>&1 &
CP=$!
for i in $(seq 1 60); do grep -q "All calls up" $LOG/callers.log && break; sleep 0.5; done
sleep 9.5
$RX "denoise 1001 on"
sleep 8
$RX "denoise 1001 off"; $RX "denoise 1002 on"
grep -q '"1002": true' $FILE && ! grep -q 1001 $FILE && ok "kept in the file" || bad "file: $(cat $FILE)"
wait $CP
python3 - $LOG/callers.log <<'PY' || fail
import sys
rx = {}
for line in open(sys.argv[1]):
    p = line.split()
    if p and p[0] == "RX" and int(p[2]) == 2: rx[int(p[1])] = float(p[3])
def level(a, b):
    v = [x for t, x in rx.items() if a * 1000 <= t < b * 1000]
    return sum(v) / len(v) if v else -99
plain, on, other = level(5.5, 7.5), level(13.5, 15.5), level(21.5, 23.5)
print("the tone: %.1f dB as it is, %.1f with noise reduction, %.1f with it for another node" % (plain, on, other))
good = plain > -30 and on < plain - 30 and abs(other - plain) < 1
print("  ok   only the node that has it is changed" if good else "  FAIL")
sys.exit(0 if good else 1)
PY
stop_node

echo "---- after a restart, and edited by hand"
rm -f $SOCK
start_node $HUB AMP_CONTROL_SOCKET=$SOCK AMP_DENOISE_FILE=$FILE AMP_CODEC_SLIN48=ON
[ "$($RX "denoise 1002")" = "Node 1002: noise reduction on" ] && ok "still there" || bad "$($RX "denoise 1002")"
grep -q "noise reduction for 1 node" $LOG/node.log && ok "in the log" || bad "not in the log"
sleep 1.2
echo '{ "denoise": { "1001": true, "W1AW": true } }' > $FILE
sleep 3
$RX denoise
$RX denoise | grep -q W1AW && ok "read again by itself" || bad "not read again"
finish
