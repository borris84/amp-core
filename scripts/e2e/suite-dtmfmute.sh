#!/bin/bash
# The DTMF mute (hub), three setups at the same time:
#   on    (4570) AMP_DTMF_MUTE=ON
#   off   (4571) not set (the default)
#   trunk (4572) a core with it on, and a spoke (4573) with it off whose caller sends the DTMF
# In each of them 1001 talks (500 Hz) and the others listen. DTMF 5 is 770 and 1336 Hz, 9 is
# 852 and 1477.
#    3-8   talks, with a 5 in the audio at 5.0 to 5.3 (after 0.8 s of silence: the 500 Hz
#          tone shows a little at 770, and is heard about 0.3 s after it is sent)
#   10-12  talks
#   14-18  talks, with only 40 ms of a 9 at 15.51 to 15.55, with silence around it (what is left 
#          of a digit that a node has muted late)
#   20-24  talks, and at 22 the digits *02 come as data (a command: it moves to channel 2),
#          and *00 at 26
#   30-32  talks
. /e2e/common.sh
export AMP_HTTP_PORT=0 AMP_NET_TEST_BIND_ADDR4=0.0.0.0
CALLERS=$W/bin/stream-callers-test
mkdir -p /tmp/e2e
rm -f /tmp/e2e/dm-*
PIDS=()
hub() {  # name node port [env...]
    local name=$1 node=$2 port=$3; shift 3
    env AMP_IAX_PORT=$port AMP_NODE0_NUMBER=$node AMP_CONTROL_SOCKET=/tmp/e2e/dm-$name.sock \
        AMP_LINKS_FILE=/tmp/e2e/dm-$name.json "$@" $HUB > $LOG/hub-$name.log 2>&1 &
    PIDS+=($!)
}
echo '{"links": [{"node": "999999", "mode": "T", "trunk": true, 
    "target": "iax:amptrunk@127.0.0.1:4572/999999,s3cret"}]}' > /tmp/e2e/dm-spoke.json
hub on 999999 4570 AMP_DTMF_MUTE=ON
hub off 999999 4571
hub core 999999 4572 AMP_DTMF_MUTE=ON AMP_TRUNK_SPOKES=999998 AMP_TRUNK_SECRET=s3cret
sleep 2
hub spoke 999998 4573
sleep 6

SCRIPT="0:1:talk=off,0:2:talk=off,0:3:talk=off,0:4:talk=off,0:5:talk=off"
SCRIPT="$SCRIPT,3:1:talk=on,4.2:1:mute=on,5:1:dial=5,5:1:mute=off,5.3:1:dial=off,8:1:talk=off,10:1:talk=on,12:1:talk=off"
SCRIPT="$SCRIPT,14:1:talk=on,15:1:mute=on,15.51:1:dial=9,15.51:1:mute=off,15.55:1:mute=on,15.55:1:dial=off,16:1:mute=off,18:1:talk=off"
COMMAND=",20:1:talk=on,22:1:dtmf=*02,24:1:talk=off,26:1:dtmf=*00,30:1:talk=on,32:1:talk=off"
callers() {  # name port base script
    STREAM_CALLERS_PORT_BASE=$3 STREAM_CALLERS_RX_BUCKET_MS=100 STREAM_CALLERS_SCRIPT="$4" \
        $CALLERS 127.0.0.1:$2 $5 $6 0.2 > $LOG/rx-$1.log 2>&1 &
    CP+=($!)
}
CP=()
callers on 4570/999999 4620 "$SCRIPT$COMMAND" 35 500,770,1336,852,1477
callers off 4571/999999 4640 "$SCRIPT$COMMAND" 35 500,770,1336,852,1477
callers spoke 4573/999998 4660 "$SCRIPT" 21 500,770,1336,852,1477
callers core 4572/999999 4680 "0:1:talk=off,0:2:talk=off,0:3:talk=off,0:4:talk=off,0:5:talk=off" 21 500,770,1336,852,1477
for i in $(seq 1 100); do grep -q "All calls up" $LOG/rx-on.log && break; sleep 0.1; done
RX="$W/bin/amp-rx -s /tmp/e2e/dm-on.sock"
sleep 7
$RX calls | grep -E "^1001 " | tee $LOG/out.log
grep -q "DTMF mute" $LOG/out.log && echo "  ok   1001 is shown as muted" || { echo "  FAIL"; fail; }
sleep 4
$RX calls | grep -E "^1001 " | grep -q "DTMF mute" && { echo "  FAIL still shown as muted"; fail; } || echo "  ok   and not in its next transmission"
wait ${CP[@]}

echo "---- the logs"
grep -h "sent DTMF\|callers that send DTMF" $LOG/hub-on.log | sed 's/^/  on:   /'
[ $(grep -c "1001 sent DTMF" $LOG/hub-on.log) -eq 3 ] && echo "  ok   three transmissions were muted" || { echo "  FAIL"; fail; }
grep -q "1001 sent DTMF 5" $LOG/hub-on.log && grep -q "1001 sent DTMF 9" $LOG/hub-on.log && grep -q "1001 sent DTMF \*" $LOG/hub-on.log && 
    echo "  ok   for a 5, a 9 and a *" || { echo "  FAIL"; fail; }
grep -q "sent DTMF" $LOG/hub-off.log $LOG/hub-core.log $LOG/hub-spoke.log && { echo "  FAIL muted where it shouldn't be"; fail; } || 
    echo "  ok   none where it is off, nor on the trunk"
for h in on off; do
    grep -qi "channel 2" $LOG/hub-$h.log && echo "  ok   the command worked ($h)" || { echo "  FAIL no command ($h)"; fail; }
done

python3 - $LOG <<'PY' || fail
import sys
failed = False
def check(ok, msg):
    global failed
    print(("  ok   " if ok else "  FAIL ") + msg); failed |= not ok
def load(name):
    rx = {}
    for line in open(sys.argv[1] + "/rx-" + name + ".log"):
        p = line.split()
        if p and p[0] == "RX":
            rx[(int(p[2]), int(p[1]) / 1000.0)] = dict(zip([500, 770, 1336, 852, 1477, "all"], map(float, p[3:])))
    # The loudest that call 2 hears a tone in a time
    return lambda hz, t0, t1: max([x[hz] for (c, t), x in rx.items() if c == 2 and t0 <= t < t1] or [-120.0])
on, off, core = load("on"), load("off"), load("core")
for name, l in ("on", on), ("off", off), ("core", core):
    v = l(500, 3.5, 5);    check(v > -30, "%s: 1001 is heard before the digit (%.0f dB)" % (name, v))
    v = l(500, 10.5, 12);  check(v > -30, "%s: and in the next transmission (%.0f dB)" % (name, v))
    v = l(500, 14.5, 15);  check(v > -30, "%s: and before the short digit (%.0f dB)" % (name, v))
v = max(on(770, 4.9, 9), on(1336, 4.9, 9));       check(v < -60, "on: nothing is heard of the 5 (%.0f dB)" % v)
v = on("all", 5.4, 9.5);                          check(v < -60, "on: nor of the rest of that transmission (%.0f dB)" % v)
v = max(on(852, 15.4, 16), on(1477, 15.4, 16));   check(v < -60, "on: nothing is heard of the short 9 (%.0f dB)" % v)
v = on("all", 15.5, 19.5);                        check(v < -60, "on: nor of the rest of that transmission (%.0f dB)" % v)
v = on(500, 20.5, 22);                            check(v > -30, "on: heard until the digits that come as data (%.0f dB)" % v)
v = on(500, 22.5, 24.5);                          check(v < -60, "on: and not after them (%.0f dB)" % v)
v = on(500, 30.5, 32);                            check(v > -30, "on: heard again (%.0f dB)" % v)
for name, l in ("off", off), ("core", core):
    v = min(l(770, 5, 5.6), l(1336, 5, 5.6));     check(v > -35, "%s: the 5 is heard (%.0f dB)" % (name, v))
    v = l(500, 6, 8);                             check(v > -30, "%s: and the rest of the transmission (%.0f dB)" % (name, v))
    v = l(852, 15.4, 16);                         check(v > -45, "%s: the short 9 is heard (%.0f dB)" % (name, v))
    v = l(500, 16.5, 18);                         check(v > -30, "%s: and the rest of the transmission (%.0f dB)" % (name, v))
sys.exit(1 if failed else 0)
PY
kill ${PIDS[@]} 2>/dev/null
finish
