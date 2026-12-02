#!/bin/bash
# Channels on the hub: three callers each send their own tone all of the time (500, 
# 700 and 900 Hz) and each one's audio is measured for the tones that it hears:
#  - all of them in the main channel hear each other
#  - calls 2 and 3 both send *01: they hear each other and not call 1, and call 1 hears neither
#  - call 2 sends *00: back in the main channel with call 1, call 3 is alone in channel 1
#  - a channel that doesn't exist is refused
#  - call 3 stops talking: after the idle time it is sent back and everyone hears everyone
# and nothing that is reported outside changes: the hub still has all three connected
# (its list of linked nodes and the stats that go to AllStarLink).
. /e2e/common.sh
export AMP_IAX_PORT=4570 AMP_HTTP_PORT=0 AMP_NET_TEST_BIND_ADDR4=0.0.0.0
export AMP_CHANNEL_IDLE_SEC=8
SLOG=/tmp/e2e/channels-stats.log
SOCK=/tmp/e2e/channels.sock
RX="$W/bin/amp-rx -s $SOCK"
mkdir -p /tmp/e2e
rm -f $SLOG $SOCK
python3 /e2e/stats-stub.py 8096 $SLOG &
STUB_PID=$!
sleep 1

start_node $HUB AMP_ASL_STAT_URL=http://127.0.0.1:8096/uhandler.php AMP_ASL_STAT_INTERVAL_SEC=10 \
    AMP_CONTROL_SOCKET=$SOCK
grep "Channels 1 to" $LOG/node.log | head -1 

SCRIPT="8:2:dtmf=*01,12:3:dtmf=*01,30:2:dtmf=*00,47:1:dtmf=*050,50:3:talk=off,62:3:talk=on"
STREAM_CALLERS_SCRIPT="$SCRIPT" $W/bin/stream-callers-test 127.0.0.1:4570/999999 78 500,700,900 0.2 > $LOG/callers.log 2>&1 &
CP=$!
# While calls 2 and 3 are in channel 1: the hub still says that all three are connected
for i in $(seq 1 60); do grep -q "All calls up" $LOG/callers.log && break; sleep 0.5; done
sleep 25
echo "---- while calls 2 and 3 are in channel 1"
$RX "rpt show variables 999999" | grep -E "RPT_NUMLINKS|RPT_LINKS|RPT_ALINKS"
[ "$($RX "rpt show variables 999999" | sed -n 's/^   RPT_NUMLINKS=//p')" = "3" ] && echo "  ok   three nodes are connected" || { echo "  FAIL"; fail; }
wait $CP
grep -E "^(callers done|FAIL)" $LOG/callers.log

echo "---- what was said to each"
grep -E "TTS request: \"(You are|Channel|There)" $LOG/node.log | sed 's/^.*TTS request: //' 
check() {
    if grep -q "TTS request: \"$1\"" $LOG/node.log; then echo "  ok   said: $1"; else echo "  FAIL not said: $1"; fail; fi
}
check "You are now in channel 1. You are the only node here."
check "You are now in channel 1. There is 1 other node here."
check "You are now in the main channel. There is 1 other node here."
check "Channel 50 is not available. The channels are 1 to 9."
check "Channel 1 has been idle. You are now back in the main channel. There are 2 other nodes here."

echo "---- who hears whom"
python3 /e2e/channels-check.py $LOG/callers.log || fail

echo "---- what was reported to the stats server: always all three nodes, whatever the channel"
python3 - $SLOG <<'PY' || fail
import sys
from urllib.parse import parse_qs
rows = []
for line in open(sys.argv[1]):
    ts, _, q = line.rstrip("\n").partition(" ")
    d = {k: v[0] for k, v in parse_qs(q, keep_blank_values=True).items()}
    if "nodes" in d:
        rows.append((float(ts), d["nodes"]))
full = [r for r in rows if len(r[1].split(",")) == 3]
print("  %d reports, %d of them with all three nodes: %s" % (len(rows), len(full), [r[1] for r in rows][-9:]))
# Once all three were there, the list never got smaller until they left (the calls are 
# still up when the callers exit, so there is no end to it)
first = rows.index(full[0]) if full else 0
bad = [r[1] for r in rows[first:] if len(r[1].split(",")) != 3]
ok = bool(full) and not bad and all(set(r[1].split(",")) == {"T1001", "T1002", "T1003"} for r in full)
print("  ok   no node was ever left out of the report, or reported as anything else" if ok else "  FAIL %s" % bad)
sys.exit(0 if ok else 1)
PY
finish
