#!/bin/bash
# The jitter buffer: how long after it is sent call 1's tone gets to call 2, with a fixed 
# delay and with the adaptive one, and on networks with jitter and stalls (jitter-relay.py).
. /e2e/common.sh
export AMP_IAX_PORT=4570 AMP_HTTP_PORT=0 AMP_NET_TEST_BIND_ADDR4=0.0.0.0
PORT=5200
# Three transmissions of 3 s, at 2, 7 and 12 s. For each: ms until it is heard, and how many of its 
# 150 frames the node dropped for being late
S="0:1:talk=off,0:2:talk=off"
for t in 2 7 12; do S="$S,$t:1:talk=on,$((t + 3)):1:talk=off"; done
talk() {  # [port to call]
    PORT=$((PORT + 10))
    STREAM_CALLERS_PORT_BASE=$PORT STREAM_CALLERS_RX_BUCKET_MS=20 STREAM_CALLERS_SCRIPT="$S" \
        $W/bin/stream-callers-test 127.0.0.1:${1:-4570}/999999 17 500,900 0.2 > $LOG/callers.log 2>&1
    grep "^RX " $LOG/callers.log | awk '$3 == 2 && $4 > -30 { 
        for (t = 2; t <= 12; t += 5) if ($2 >= t * 1000 && $2 < t * 1000 + 4000 && !(t in first)) first[t] = $2 - t * 1000 }
        END { for (t = 2; t <= 12; t += 5) print (t in first) ? first[t] : 9999 }' > $LOG/delay.txt
    LOST=$(grep -c "Discarding" $LOG/node.log)
    echo "  heard after $(paste -sd, $LOG/delay.txt | sed 's/,/, /g') ms; $LOST late frames dropped"
    grep -E "Start TS|goes up" $LOG/node.log | tail -4 | cut -c1-110 | sed 's/^/  log: /'
    THIRD=$(tail -1 $LOG/delay.txt)
}

relay() {  # <most ms> [<stall ms>]
    python3 /e2e/jitter-relay.py 4571 4570 "$@" & RELAY=$!
    # (what is sent before it listens is lost, and so is the call)
    for _ in $(seq 100); do grep -qi ":11DB " /proc/net/udp && return; sleep 0.1; done
    echo "  FAIL the relay didn't start"; fail
}

echo "==== Fixed 200 ms"
start_node $HUB AMP_JITTER_MIN_MS=200 AMP_JITTER_MAX_MS=200
talk; FIXED=$THIRD
stop_node

echo "==== The default: 40 to 200 ms"
start_node $HUB
grep -q "jitter buffer 40 to 200 ms" $LOG/node.log && echo "  ok   on by default" || fail
talk; NEW=$THIRD
[ $((FIXED - NEW)) -ge 110 ] && echo "  ok   $((FIXED - NEW)) ms sooner" || fail
[ $LOST = 0 ] && echo "  ok   nothing lost" || fail
stop_node

echo "==== Each packet up to 80 ms late"
start_node $HUB
relay 80
talk 4571
kill $RELAY
[ $THIRD -gt $NEW ] && [ $THIRD -lt $FIXED ] && echo "  ok   the delay is in between" || fail
[ $LOST -le 9 ] && echo "  ok   at most 2% lost" || fail
stop_node

echo "==== 120 ms of nothing every 3 s"
start_node $HUB
relay 5 120
talk 4571
kill $RELAY
[ $LOST -le 9 ] && echo "  ok   at most 2% lost" || fail
finish
