#!/bin/bash
# Pauses in a transmission that are nothing but zeros (ex: a noise gate): those who
# listen stay keyed, nobody else is turned down for it, and a station that never
# unkeys doesn't hold them for more than 5 s. Calls 1, 2 and 3 send 500, 700 and 900 Hz.
. /e2e/common.sh
export AMP_IAX_PORT=4570 AMP_HTTP_PORT=0 AMP_NET_TEST_BIND_ADDR4=0.0.0.0
start_node $HUB
# (call 3 never sends an unkey)
S="0:1:talk=off,0:2:talk=off,0:3:talk=stop"
S="$S,2:1:talk=on,3:1:mute=on,9:1:mute=off,10:1:talk=off"
S="$S,12:2:talk=on,14:2:talk=off"
S="$S,16:1:talk=on,17:1:mute=on,18:2:talk=on,20:2:talk=off,21:1:talk=off,21:1:mute=off"
S="$S,23:3:talk=on,24:3:mute=on,32:3:mute=off,33:3:talk=stop"
STREAM_CALLERS_RX_BUCKET_MS=100 STREAM_CALLERS_SCRIPT="$S" \
    $W/bin/stream-callers-test 127.0.0.1:4570/999999 35 500,700,900 0.2 > $LOG/callers.log 2>&1
python3 /e2e/silence-check.py $LOG/callers.log || fail
finish
