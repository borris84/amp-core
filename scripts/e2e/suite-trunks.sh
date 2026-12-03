#!/bin/bash
# Shared channels between hubs: a core (C, 999999 on 4570) and two spokes (A 999998 on
# 4571, B 999997 on 4572) that keep trunk links to it. Each hub has callers; call 1 on
# C sends 500 Hz, on A 700 Hz, on B 900 Hz.
#   main channel: everyone hears everyone, through the core
#   A's and B's call 1 move to channel 2: they hear each other (channel calls open on
#   demand), C's call 1 in the main channel doesn't hear them and they don't hear it
#   C's call 1 moves to channel 2 too: A and B hear it
#   A's call 1 goes back to main: A's channel call closes after the idle time
#   C keeps talking in channel 2 and B's (silent) call 1 stays there, since the channel
#   isn't quiet anywhere; when it goes quiet everywhere both go back to main
# Then: the membership (channels), the core restarting, and the checks on who may trunk.
. /e2e/common.sh
export AMP_HTTP_PORT=0 AMP_NET_TEST_BIND_ADDR4=0.0.0.0 AMP_TRUNK_CHANNEL_IDLE_SEC=5 AMP_CHANNEL_IDLE_SEC=10
CALLERS=$W/bin/stream-callers-test
SECRET=trunk-s3cret
rx() { echo "$W/bin/amp-rx -s /tmp/e2e/$1.sock"; }
RC=$(rx c); RA=$(rx a); RB=$(rx b)
mkdir -p /tmp/e2e
spoke_links() {  # file secret
    cat > $1 <<JSON
{"links": [{"node": "999999", "mode": "T", "trunk": true,
            "target": "iax:amptrunk@127.0.0.1:4570/999999,$2"}]}
JSON
}
spoke_links /tmp/e2e/la.json $SECRET
spoke_links /tmp/e2e/lb.json $SECRET

C_ENV="AMP_IAX_PORT=4570 AMP_CONTROL_SOCKET=/tmp/e2e/c.sock AMP_LINKS_FILE=/tmp/e2e/lc.json \
    AMP_TRUNK_SPOKES=999998,999997 AMP_TRUNK_SECRET=$SECRET"
start_node $HUB $C_ENV
PIDS=()
hub() {  # name node port links [env...]
    local name=$1 node=$2 port=$3 links=$4; shift 4
    env AMP_IAX_PORT=$port AMP_NODE0_NUMBER=$node AMP_CONTROL_SOCKET=/tmp/e2e/$name.sock \
        AMP_LINKS_FILE=$links "$@" $HUB > $LOG/hub-$name.log 2>&1 &
    PIDS+=($!)
    eval "PID_$name=$!"
}
hub a 999998 4571 /tmp/e2e/la.json
hub b 999997 4572 /tmp/e2e/lb.json
wait_for() {  # seconds command...
    local n=$1; shift
    for i in $(seq 1 $((n * 2))); do "$@" && return 0; sleep 0.5; done
    return 1
}
has_call() { $1 calls | grep -E "^$2 " | grep -q "$3"; }

echo "==== Trunks come up"
wait_for 15 has_call "$RA" 999999 "trunk" && echo "  ok   A has its trunk to C" || { echo "  FAIL"; $RA calls; fail; }
wait_for 10 has_call "$RB" 999999 "trunk" && echo "  ok   B has its trunk to C" || { echo "  FAIL"; $RB calls; fail; }
wait_for 5 has_call "$RC" 999998 "trunk" && has_call "$RC" 999997 "trunk" && echo "  ok   C has both" || { echo "  FAIL"; $RC calls; fail; }
grep "Trunk core for" $LOG/node.log

# Callers on the three hubs (C's call 1: 500 Hz, A's: 700, B's: 900)
OFF="0:1:talk=off,0:2:talk=off,0:3:talk=off"
STREAM_CALLERS_RX_BUCKET_MS=500 STREAM_CALLERS_SCRIPT="$OFF,3:1:talk=on,6:1:talk=off,33:1:talk=on,36:1:talk=off,45:1:talk=on,48:1:talk=off,54:1:talk=on,56:1:talk=off,60:1:talk=on,62:1:talk=off,66:1:talk=on,68:1:talk=off,72:1:talk=on,74:1:talk=off" \
    $CALLERS 127.0.0.1:4570/999999 94 500,700,900 0.2 > $LOG/rx-c.log 2>&1 &
P1=$!
STREAM_CALLERS_PORT_BASE=4720 STREAM_CALLERS_RX_BUCKET_MS=500 STREAM_CALLERS_SCRIPT="$OFF,8:1:talk=on,11:1:talk=off,23:1:talk=on,26:1:talk=off" \
    $CALLERS 127.0.0.1:4571/999998 94 700,500,900 0.2 > $LOG/rx-a.log 2>&1 &
P2=$!
STREAM_CALLERS_PORT_BASE=4820 STREAM_CALLERS_RX_BUCKET_MS=500 STREAM_CALLERS_SCRIPT="$OFF,13:1:talk=on,16:1:talk=off,28:1:talk=on,31:1:talk=off,38:1:talk=on,40:1:talk=off" \
    $CALLERS 127.0.0.1:4572/999997 94 900,500,700 0.2 > $LOG/rx-b.log 2>&1 &
P3=$!
for i in $(seq 1 60); do grep -q "All calls up" $LOG/rx-c.log && grep -q "All calls up" $LOG/rx-a.log && \
    grep -q "All calls up" $LOG/rx-b.log && break; sleep 0.2; done
T0=$(date +%s.%N)
at() { local d=$(echo "$1 - ($(date +%s.%N) - $T0)" | bc); [ "${d:0:1}" != "-" ] && sleep $d; }

at 18
echo "==== A's and B's 1001 go to channel 2"
$RA "call channel 1001 2"; $RB "call channel 1001 2"
at 21
$RA calls | grep -E "^999999 "
has_call "$RA" 999999 "trunk ch 2" && echo "  ok   A opened a channel 2 call to C" || { echo "  FAIL"; fail; }
has_call "$RB" 999999 "trunk ch 2" && echo "  ok   B too" || { echo "  FAIL"; fail; }
$RC calls | grep -c "trunk ch 2" | sed 's/^/  channel calls on C: /'
echo "---- what each hub knows about the channels"
$RA channels | tee $LOG/out.log
grep -q "Channel 2: 1001; other hubs: 1001 @999997" $LOG/out.log && echo "  ok   A sees B's 1001 in channel 2" || { echo "  FAIL"; fail; }
$RC channels | tee $LOG/out.log
grep -E "^Channel 2:" $LOG/out.log | grep -q "@999998" && grep -E "^Channel 2:" $LOG/out.log | grep -q "@999997" \
    && echo "  ok   C sees both spokes' members" || { echo "  FAIL"; fail; }
$RC "rpt show variables 999999" | grep RPT_LINKS | tee $LOG/out.log
[ "$(grep -o 999998 $LOG/out.log | wc -l)" = "1" ] && echo "  ok   channel calls aren't extra links to ASL tools" || { echo "  FAIL"; fail; }
at 40
echo "==== C's 1001 goes to channel 2 too"
$RC "call channel 1001 2"
at 50
echo "==== A's 1001 goes back to main"
$RA "call channel 1001 0"
at 59
has_call "$RA" 999999 "trunk ch 2" && { echo "  FAIL A's channel call is still up"; fail; } || echo "  ok   A's channel call closed when nobody there needed it"
has_call "$RB" 999999 "trunk ch 2" && echo "  ok   B's is still up (its 1001 is still there)" || { echo "  FAIL"; fail; }
at 71
echo "==== Quiet means quiet everywhere"
$RB calls | grep -E "^1001 " | tee $LOG/out.log
grep -qE "^1001 +transceive +2 " $LOG/out.log && echo "  ok   B's 1001 is silent but stays in channel 2 while C talks there" || { echo "  FAIL"; fail; }
at 89
$RB calls | grep -E "^1001 " | tee $LOG/out.log
grep -qE "^1001 +transceive +0 " $LOG/out.log && echo "  ok   once channel 2 is quiet everywhere it goes back to main" || { echo "  FAIL"; fail; }
$RC calls | grep -E "^1001 " | grep -qE " 0 " && echo "  ok   and so does C's" || { echo "  FAIL"; $RC calls | grep -E "^1001 "; fail; }
grep -c "Channel 2 is idle" $LOG/hub-b.log | sed 's/^/  B sent channel 2 back: /'
wait $P1 $P2 $P3

python3 - $LOG/rx-c.log $LOG/rx-a.log $LOG/rx-b.log <<'PY' || fail
import sys
def load(path, cols):
    rx = {}
    for line in open(path):
        p = line.split()
        if p and p[0] == "RX" and p[2] == "1":
            v = [float(x) for x in p[3:]]
            rx[int(p[1]) / 1000.0] = {hz: v[i] for i, hz in enumerate(cols)}
    return rx
C = load(sys.argv[1], [500, 700, 900])
A = load(sys.argv[2], [700, 500, 900])
B = load(sys.argv[3], [900, 500, 700])
failed = False
def level(rx, hz, t0, t1):
    vals = [v[hz] for t, v in rx.items() if t0 <= t < t1]
    return max(vals) if vals else -120.0
def check(ok, msg):
    global failed
    print(("  ok   " if ok else "  FAIL ") + msg)
    failed |= not ok
def heard(name, rx, hz, t0, t1, want):
    l = level(rx, hz, t0 + 0.5, t1)
    check((l > -30) == want, "%s %s %d Hz (%.0f dB) %.0f-%.0f s" % (name, "hears" if want else "doesn't hear", hz, l, t0, t1))
print("---- main channel, through the core")
heard("A", A, 500, 3, 7, True); heard("B", B, 500, 3, 7, True)
heard("C", C, 700, 8, 12, True); heard("B", B, 700, 8, 12, True)
heard("C", C, 900, 13, 17, True); heard("A", A, 900, 13, 17, True)
print("---- A and B in channel 2, C in main")
heard("B", B, 700, 23, 27, True); heard("C", C, 700, 23, 27, False)
heard("A", A, 900, 28, 32, True); heard("C", C, 900, 28, 32, False)
heard("A", A, 500, 33, 37, False); heard("B", B, 500, 33, 37, False)
print("---- C in channel 2 too")
heard("A", A, 500, 45, 49, True); heard("B", B, 500, 45, 49, True)
sys.exit(1 if failed else 0)
PY

echo "==== The core restarts: the trunks come back"
stop_node
start_node $HUB $C_ENV
wait_for 30 has_call "$RA" 999999 "trunk" && echo "  ok   A's trunk is back" || { echo "  FAIL"; $RA links; fail; }
wait_for 30 has_call "$RB" 999999 "trunk" && echo "  ok   B's trunk is back" || { echo "  FAIL"; $RB links; fail; }

echo "==== Who may trunk"
spoke_links /tmp/e2e/ld.json wrong-secret
hub d 999996 4573 /tmp/e2e/ld.json AMP_TRUNK_SPOKES=12345
spoke_links /tmp/e2e/le.json $SECRET
hub e 999995 4574 /tmp/e2e/le.json
sleep 6
grep -E "Trunk call from 999996" $LOG/node.log | head -1
grep -q "authentication failed" $LOG/node.log && ! has_call "$RC" 999996 "trunk" \
    && echo "  ok   a wrong secret is refused" || { echo "  FAIL"; $RC calls; fail; }
grep -q "won't take channel calls" $LOG/hub-d.log && echo "  ok   a spoke won't be a core too" || { echo "  FAIL"; fail; }
# E isn't on the core's spoke list: its trunk (main) comes up, its channel calls don't
STREAM_CALLERS_PORT_BASE=4920 STREAM_CALLERS_SILENT=1 $CALLERS 127.0.0.1:4574/999995 10 500 0.2 > $LOG/rx-e.log 2>&1 &
PE=$!
sleep 3
$(rx e) "call channel 1001 3"
sleep 4
grep -q "Channel call from 999995 rejected: not one of AMP_TRUNK_SPOKES" $LOG/node.log \
    && echo "  ok   a channel call from a node that isn't a spoke is refused" || { echo "  FAIL"; grep -i "999995" $LOG/node.log | tail -3; fail; }
wait $PE
kill ${PIDS[@]} 2>/dev/null
finish
