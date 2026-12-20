#!/bin/bash
# Broadcasts: a core (C, 999999 on 4570) and a spoke (A, 999998 on 4571) with a trunk.
# C: AMP_BROADCAST_NODES=2001, AMP_BROADCAST_ALLOWED=2003,3003.
#   C's callers: 2002 talks 500 Hz, 2003 (allowed) 700, 2004 listens; 2005, 2006 and
#   2007 are quiet (1300, 900 and 1100 are A's tones, for the columns)
#   A's callers: 3001 talks 900 Hz, 3002 1100, 3003 (allowed) 1300, 3004 listens
#   The broadcast node 2001 (300 Hz) connects to C at 10 s and hangs up 18 s after: in the main
#   channel only it, 2003 and 3003 are heard, on both hubs. 3002 and 2006 go to channel 2
#   by DTMF during it and hear each other there.
# Then: the core stops answering in the middle of a broadcast, and A ends it by itself.
. /e2e/common.sh
export AMP_HTTP_PORT=0 AMP_NET_TEST_BIND_ADDR4=0.0.0.0 AMP_CHANNEL_MAX=3 AMP_LOOP_CHECK=OFF
CALLERS=$W/bin/stream-callers-test
SECRET=trunk-s3cret
RC="$W/bin/amp-rx -s /tmp/e2e/c.sock"
RA="$W/bin/amp-rx -s /tmp/e2e/a.sock"
mkdir -p /tmp/e2e
cat > /tmp/e2e/la.json <<JSON
{"links": [{"node": "999999", "mode": "T", "trunk": true,
            "target": "iax:amptrunk@127.0.0.1:4570/999999,$SECRET"}]}
JSON
rm -f /tmp/e2e/lc.json
start_node $HUB AMP_IAX_PORT=4570 AMP_CONTROL_SOCKET=/tmp/e2e/c.sock AMP_LINKS_FILE=/tmp/e2e/lc.json \
    AMP_TRUNK_SPOKES=999998 AMP_TRUNK_SECRET=$SECRET AMP_BROADCAST_NODES=2001 AMP_BROADCAST_ALLOWED=2003,3003
env AMP_IAX_PORT=4571 AMP_NODE0_NUMBER=999998 AMP_CONTROL_SOCKET=/tmp/e2e/a.sock \
    AMP_LINKS_FILE=/tmp/e2e/la.json $HUB > $LOG/hub-a.log 2>&1 &
A_PID=$!
wait_for() {  # seconds command...
    local n=$1; shift
    for i in $(seq 1 $((n * 2))); do "$@" && return 0; sleep 0.5; done
    return 1
}
ok() { echo "  ok   $1"; }
bad() { echo "  FAIL $1"; fail; }
wait_for 15 bash -c "$RA calls 2>/dev/null | grep -q '^999999 .*trunk'" && ok "the trunk is up" || bad "no trunk"
grep "broadcast node" $LOG/node.log | sed 's/^.*Node/  log: Node/'

echo "==== A broadcast on C, heard on both hubs; only the allowed nodes are heard with it"
STREAM_CALLERS_FIRST=2002 STREAM_CALLERS_RX_BUCKET_MS=500 \
    STREAM_CALLERS_SCRIPT="0:3:talk=off,0:4:talk=off,0:5:talk=off,0:6:talk=off,15:5:dtmf=*02,30:5:dtmf=*00" \
    $CALLERS 127.0.0.1:4570/999999 40 500,700,300,1300,900,1100 0.5 > $LOG/rx-c.log 2>&1 &
PC=$!
STREAM_CALLERS_FIRST=3001 STREAM_CALLERS_PORT_BASE=4720 STREAM_CALLERS_RX_BUCKET_MS=500 \
    STREAM_CALLERS_SCRIPT="0:4:talk=off,0:5:talk=off,0:6:talk=off,15:2:dtmf=*02,30:2:dtmf=*00" \
    $CALLERS 127.0.0.1:4571/999998 40 900,1100,1300,300,500,700 0.5 > $LOG/rx-a.log 2>&1 &
PA=$!
for i in $(seq 1 60); do grep -q "All calls up" $LOG/rx-c.log && grep -q "All calls up" $LOG/rx-a.log && break; sleep 0.2; done
T0=$(date +%s.%N)
at() { local d=$(echo "$1 - ($(date +%s.%N) - $T0)" | bc); [ "${d:0:1}" != "-" ] && sleep $d; }
at 10
STREAM_CALLERS_FIRST=2001 STREAM_CALLERS_PORT_BASE=4820 STREAM_CALLERS_ALLOW_END=1 STREAM_CALLERS_SCRIPT="18:1:hangup" \
    $CALLERS 127.0.0.1:4570/999999 20 300 0.5 > $LOG/rx-bc.log 2>&1 &
PB=$!
at 24
$RC calls > $LOG/calls-c.txt; $RA calls > $LOG/calls-a.txt
sed 's/^/  C: /' $LOG/calls-c.txt; sed 's/^/  A: /' $LOG/calls-a.txt
grep -q "^2002 .*not heard" $LOG/calls-c.txt && ok "C shows 2002 as not heard" || bad "2002 isn't shown so"
grep -q "^2003 .*transceive" $LOG/calls-c.txt && ok "and 2003 (allowed) as it was" || bad "2003"
grep -q "^3001 .*not heard" $LOG/calls-a.txt && ok "A shows 3001 as not heard" || bad "3001 isn't shown so"
grep -q "^3002 .*transceive *2 " $LOG/calls-a.txt && ok "3002 is in channel 2, heard there" || bad "3002"
grep -q "^999999 .*trunk" $LOG/calls-a.txt && ok "the trunk itself isn't muted" || bad "the trunk"
wait $PC $PA $PB
grep -h "Broadcast:" $LOG/node.log $LOG/hub-a.log | sed 's/^.*Broadcast/  log: Broadcast/' | sort | uniq -c | sed 's/^ */  /'
grep -q "Broadcast: 2001, the main channel hears only it and 2003,3003" $LOG/node.log && ok "C says so" || bad "C's log"
grep -q "Broadcast: 2001 (on another hub), the main channel hears only it and 2003,3003" $LOG/hub-a.log && ok "A says so" || bad "A's log"
grep -q "Broadcast: 2002 is transmitting, it isn't heard" $LOG/node.log && ok "C logs 2002" || bad "2002 not logged"
grep -q "Broadcast: 3001 is transmitting, it isn't heard" $LOG/hub-a.log && ok "A logs 3001" || bad "3001 not logged"
grep -q "Broadcast: over" $LOG/node.log && grep -q "Broadcast: over" $LOG/hub-a.log && ok "both say when it is over" || bad "not over"

python3 - $LOG/rx-c.log $LOG/rx-a.log <<'PY' || fail
import sys
def rx(path, cols):
    r = {}
    for line in open(path):
        p = line.split()
        if p and p[0] == "RX":
            r.setdefault(int(p[2]), {})[int(p[1]) / 1000.0] = dict(zip(cols, map(float, p[3:])))
    return r
C = rx(sys.argv[1], [500, 700, 300, 1300, 900, 1100])
A = rx(sys.argv[2], [900, 1100, 1300, 300, 500, 700])
def level(r, call, hz, t0, t1):
    v = [x[hz] for t, x in r[call].items() if t0 <= t < t1]
    return max(v) if v else -120.0
failed = False
def heard(r, call, who, hz, t0, t1, yes):
    global failed
    l = level(r, call, hz, t0, t1)
    ok = l > -30 if yes else l < -60
    print(("  ok   " if ok else "  FAIL ") + "%s %s %d Hz from %g to %g s (%.0f dB)" %
          (who, "hears" if yes else "doesn't hear", hz, t0, t1, l))
    failed |= not ok
    if not ok:
        print("         by the half second: " + " ".join("%g:%.0f" % (t, x[hz]) for t, x in
              sorted(r[call].items()) if t0 - 1 <= t < t1 + 1))
# (the broadcast is over at about 29 s; channel 2's announcement is over by about 23 s)
B, D, E = (3, 9), (14, 27), (33, 39)
print("  -- before")
for hz in (500, 700, 900, 1300): heard(C, 3, "2004 (C)", hz, *B, True)
for hz in (500, 700, 900, 1100, 1300): heard(A, 4, "3004 (A)", hz, *B, True)
print("  -- during the broadcast")
for hz in (300, 700, 1300): heard(C, 3, "2004 (C)", hz, *D, True)
for hz in (500, 900): heard(C, 3, "2004 (C)", hz, *D, False)
for hz in (300, 700, 1300): heard(A, 4, "3004 (A)", hz, *D, True)
for hz in (500, 900): heard(A, 4, "3004 (A)", hz, *D, False)
heard(A, 4, "3004 (A)", 1100, 14, 16, False)
heard(C, 1, "2002 (muted, C)", 300, *D, True)
heard(A, 1, "3001 (muted, A)", 300, *D, True)
heard(C, 5, "2006 (channel 2, C)", 1100, 23.5, 27, True)
heard(C, 5, "2006 (channel 2, C)", 300, 23.5, 27, False)
print("  -- after")
for hz in (500, 700, 900, 1100, 1300): heard(C, 3, "2004 (C)", hz, *E, True)
for hz in (500, 700, 900, 1100, 1300): heard(A, 4, "3004 (A)", hz, *E, True)
sys.exit(1 if failed else 0)
PY

echo "==== The core stops answering during a broadcast: A ends it by itself"
STREAM_CALLERS_FIRST=2001 STREAM_CALLERS_PORT_BASE=4820 STREAM_CALLERS_ALLOW_END=1 STREAM_CALLERS_SILENT=1 \
    $CALLERS 127.0.0.1:4570/999999 60 300 0.5 > $LOG/rx-bc2.log 2>&1 &
PB=$!
N=$(grep -c "Broadcast: over" $LOG/hub-a.log)
wait_for 10 bash -c "[ \$(grep -c 'Broadcast: 2001 (on another hub)' $LOG/hub-a.log) -ge 2 ]" && ok "A has it" || bad "A hasn't"
kill -STOP $NODE_PID
S=$(date +%s)
wait_for 40 bash -c "[ \$(grep -c 'Broadcast: over' $LOG/hub-a.log) -gt $N ]" && ok "over on A after $(( $(date +%s) - S )) s" || bad "A still has it"
kill -CONT $NODE_PID
kill $PB $A_PID 2>/dev/null
finish
