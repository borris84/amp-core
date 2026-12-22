#!/bin/bash
# Links between nodes (hub): app_rpt's ilink functions from the control socket and AMI,
# monitor links, permanent links that are dialed again, and allmon3's AMI conversation.
# Hub A (999999, port 4570) links to hub B (999998, port 4571) with an explicit target.
. /e2e/common.sh
export AMP_HTTP_PORT=0 AMP_NET_TEST_BIND_ADDR4=0.0.0.0
SA=/tmp/e2e/a.sock
SB=/tmp/e2e/b.sock
LINKS=/tmp/e2e/links.json
AMI_USERS=/tmp/e2e/ami.json
RA="$W/bin/amp-rx -s $SA"
RB="$W/bin/amp-rx -s $SB"
CALLERS=$W/bin/stream-callers-test
B_TARGET="iax:radio@127.0.0.1:4571/999998,NONE"
mkdir -p /tmp/e2e
rm -f $SA $SB $LINKS
cat > $AMI_USERS <<JSON
{"users": [{"username": "allmon", "secret": "s3cret", "permit": ["127.0.0.1"]},
           {"username": "viewer", "secret": "look", "write": false}]}
JSON

B_PID=""
start_b() {
    env AMP_IAX_PORT=4571 AMP_NODE0_NUMBER=999998 AMP_CONTROL_SOCKET=$SB \
        AMP_LINKS_FILE=/tmp/e2e/links-b.json $HUB >> $LOG/hub-b.log 2>&1 &
    B_PID=$!
    sleep 2
}
stop_b() { [ -n "$B_PID" ] && kill $B_PID 2>/dev/null; B_PID=""; sleep 1; }
connected() {  # rx node -> 0 if it's in "calls" as an established call
    $1 calls | grep -E "^$2 " | grep -vq connecting
}
wait_for() {  # seconds command... : waits until the command succeeds
    local n=$1; shift
    for i in $(seq 1 $((n * 2))); do "$@" && return 0; sleep 0.5; done
    return 1
}
# Callers on both hubs: A's call 1 talks 500 Hz from 3 to 6 s, B's call 1 talks 700 Hz
# from 8 to 11 s (each analyses 500 and 700 Hz)
audio() {  # name
    STREAM_CALLERS_RX_BUCKET_MS=500 STREAM_CALLERS_SCRIPT="0:1:talk=off,0:2:talk=off,3:1:talk=on,6:1:talk=off" \
        $CALLERS 127.0.0.1:4570/999999 14 500,700 0.2 > $LOG/$1-a.log 2>&1 &
    local pa=$!
    STREAM_CALLERS_PORT_BASE=4720 STREAM_CALLERS_RX_BUCKET_MS=500 \
        STREAM_CALLERS_SCRIPT="0:1:talk=off,0:2:talk=off,8:1:talk=on,11:1:talk=off" \
        $CALLERS 127.0.0.1:4571/999998 14 700,500 0.2 > $LOG/$1-b.log 2>&1 &
    local pb=$!
    wait $pa $pb
}
heard() {  # log column t0 t1 -> the loudest level (dB) call 1 heard of that tone
    python3 -c "
import sys
best = -120.0
for line in open('$1'):
    p = line.split()
    if p and p[0] == 'RX' and p[2] == '1' and $3 * 1000 <= int(p[1]) < $4 * 1000:
        best = max(best, float(p[3 + $2]))
print('%.0f' % best)"
}

start_node $HUB AMP_IAX_PORT=4570 AMP_CONTROL_SOCKET=$SA AMP_LINKS_FILE=$LINKS \
    AMP_AMI_USERS_FILE=$AMI_USERS AMP_AMI_BIND=127.0.0.1:5038
start_b
grep "AMI on" $LOG/node.log

echo "==== 1. ilink 3: A links to B (transceive)"
$RA "rpt cmd 999999 ilink 3 $B_TARGET"
wait_for 10 connected "$RA" 999998 && echo "  ok   A has B" || { echo "  FAIL"; $RA calls; fail; }
wait_for 5 connected "$RB" 999999 && echo "  ok   B has A" || { echo "  FAIL"; $RB calls; fail; }
$RA calls
$RA "rpt lstats 999999"
$RA "rpt cmd 999999 ilink 3 $B_TARGET" | grep -q "already connected" && echo "  ok   a second ilink 3 is a no-op" || { echo "  FAIL"; fail; }
audio t1
A500=$(heard $LOG/t1-b.log 1 3 8); B700=$(heard $LOG/t1-a.log 1 8 13)
echo "  B's caller hears A's (500 Hz) at $A500 dB, A's caller hears B's (700 Hz) at $B700 dB"
[ "$A500" -gt -30 ] && [ "$B700" -gt -30 ] && echo "  ok   both ways" || { echo "  FAIL"; fail; }

echo "==== 2. allmon3 over AMI"
python3 /e2e/ami-check.py 127.0.0.1 5038 999999 999998 || fail

echo "==== 3. ilink 2: monitor (A hears B, B doesn't hear A)"
$RA "rpt cmd 999999 ilink 2 999998"
$RA calls | grep 999998
audio t2
A500=$(heard $LOG/t2-b.log 1 3 8); B700=$(heard $LOG/t2-a.log 1 8 13)
echo "  B's caller hears A's at $A500 dB, A's caller hears B's at $B700 dB"
[ "$A500" -lt -60 ] && [ "$B700" -gt -30 ] && echo "  ok   one way" || { echo "  FAIL"; fail; }

echo "==== 4. ilink 13: a permanent link is dialed again when B comes back"
$RA "rpt cmd 999999 ilink 13 $B_TARGET"
cat $LINKS
grep -q '"node": "999998"' $LINKS && grep -q "$B_TARGET" $LINKS && echo "  ok   in the links file" || { echo "  FAIL"; fail; }
echo "---- B restarts: it says it doesn't know the call (INVAL), A hangs up and dials again"
N0=$(grep -c "Link: dialing 999998" $LOG/node.log)
stop_b
sleep 2
start_b
wait_for 20 grep -q "got INVAL" $LOG/node.log && echo "  ok   A got INVAL" || { echo "  FAIL no INVAL"; fail; }
wait_for 25 bash -c "[ \$(grep -c 'Link: dialing 999998' $LOG/node.log) -gt $N0 ]" && echo "  ok   and dialed again" || { echo "  FAIL"; fail; }
wait_for 25 connected "$RA" 999998 && echo "  ok   linked again" || { echo "  FAIL"; $RA links; fail; }
wait_for 10 connected "$RB" 999999 && echo "  ok   B has A again" || { echo "  FAIL"; $RB calls; fail; }
$RA links | tee $LOG/out.log
grep -q "999998 .*transceive.*connected" $LOG/out.log && echo "  ok   shown as connected" || { echo "  FAIL"; fail; }
echo "---- after an A restart too"
stop_node
start_node $HUB AMP_IAX_PORT=4570 AMP_CONTROL_SOCKET=$SA AMP_LINKS_FILE=$LINKS
wait_for 15 connected "$RA" 999998 && echo "  ok   dialed at startup" || { echo "  FAIL"; $RA links; fail; }
grep "permanent link(s) from" $LOG/node.log

echo "==== 5. ilink 1 on a permanent link: dropped, and dialed again"
$RA "rpt cmd 999999 ilink 1 999998" | tee $LOG/out.log
grep -q "dialed again" $LOG/out.log && echo "  ok   says so" || { echo "  FAIL"; fail; }
sleep 2
wait_for 20 connected "$RA" 999998 && echo "  ok   back" || { echo "  FAIL"; fail; }

echo "==== 6. ilink 11: not permanent any more"
$RA "rpt cmd 999999 ilink 11 999998"
grep -q 999998 $LINKS && { echo "  FAIL still in the file"; fail; } || echo "  ok   out of the file"
sleep 12
connected "$RA" 999998 && { echo "  FAIL dialed again"; fail; } || echo "  ok   not dialed again"

echo "==== 7. ilink 6 and *71: everything but permanent links"
$RA "rpt cmd 999999 ilink 3 $B_TARGET"
wait_for 10 connected "$RA" 999998 || { echo "  FAIL no link"; fail; }
$RA "rpt cmd 999999 ilink 6 0"
wait_for 5 bash -c "! $RA calls | grep -q '^999998 '" && echo "  ok   ilink 6" || { echo "  FAIL"; fail; }
$RA "rpt cmd 999999 ilink 3 $B_TARGET"
wait_for 10 connected "$RA" 999998 || { echo "  FAIL no link"; fail; }
$RA "rpt fun 999999 *71"
wait_for 5 bash -c "! $RA calls | grep -q '^999998 '" && echo "  ok   *71" || { echo "  FAIL"; fail; }

echo "==== 8. DTMF from a caller: *1<node> disconnects, and AMP_DTMF_LINK_NODES limits who can"
dtmf_drop() {  # port base
    $RA "rpt cmd 999999 ilink 3 $B_TARGET" > /dev/null
    wait_for 10 connected "$RA" 999998 || { echo "  FAIL no link"; fail; }
    STREAM_CALLERS_PORT_BASE=$1 STREAM_CALLERS_SCRIPT="0:1:talk=off,1:1:dtmf=*1999998" \
        $CALLERS 127.0.0.1:4570/999999 6 500 0.2 > $LOG/dtmf.log 2>&1
}
dtmf_drop 4800
wait_for 5 bash -c "! $RA calls | grep -q '^999998 '" && echo "  ok   *1999998 dropped B" || { echo "  FAIL"; $RA calls; fail; }
grep "DTMF \*1999998" $LOG/node.log | tail -1 | cut -c1-120
stop_node
start_node $HUB AMP_IAX_PORT=4570 AMP_CONTROL_SOCKET=$SA AMP_LINKS_FILE=$LINKS AMP_DTMF_LINK_NODES=1234,W1AW
dtmf_drop 4820
sleep 2
connected "$RA" 999998 && echo "  ok   a caller not in the list can't" || { echo "  FAIL"; fail; }
grep -q "not in AMP_DTMF_LINK_NODES" $LOG/node.log && echo "  ok   logged" || { echo "  FAIL"; fail; }

echo "==== 8b. AMP_DISCONNECT_ALL_KEEP: ilink 6 and *71 leave those nodes, ilink 1 doesn't"
stop_node
start_node $HUB AMP_IAX_PORT=4570 AMP_CONTROL_SOCKET=$SA AMP_LINKS_FILE=$LINKS "AMP_DISCONNECT_ALL_KEEP=999998, w1aw"
grep -q "disconnect all (ilink 6) leaves 999998, w1aw" $LOG/node.log && echo "  ok   logged" || { echo "  FAIL"; fail; }
$RA "rpt cmd 999999 ilink 3 $B_TARGET" > /dev/null
wait_for 10 connected "$RA" 999998 || { echo "  FAIL no link"; fail; }
STREAM_CALLERS_PORT_BASE=4840 STREAM_CALLERS_ALLOW_END=1 STREAM_CALLERS_SCRIPT="0:1:talk=off" \
    $CALLERS 127.0.0.1:4570/999999 12 500 0.2 > $LOG/keep.log 2>&1 &
KP=$!
for i in $(seq 1 50); do grep -q "All calls up" $LOG/keep.log && break; sleep 0.1; done
$RA "rpt cmd 999999 ilink 6 0" | tee $LOG/out.log
grep -q "Disconnecting 1 connection (permanent links stay, and 999998)" $LOG/out.log && \
    echo "  ok   the caller is dropped, 999998 is kept" || { echo "  FAIL"; fail; }
sleep 2
connected "$RA" 999998 && echo "  ok   still linked" || { echo "  FAIL"; fail; }
$RA "rpt fun 999999 *71" | tee $LOG/out.log
sleep 2
connected "$RA" 999998 && echo "  ok   *71 keeps it too" || { echo "  FAIL"; fail; }
$RA "rpt cmd 999999 ilink 1 999998"
wait_for 5 bash -c "! $RA calls | grep -q '^999998 '" && echo "  ok   ilink 1 drops it" || { echo "  FAIL"; fail; }
wait $KP

echo "==== 9. Bad input"
$RA "rpt cmd 999999 ilink 3"
$RA "rpt cmd 999999 ilink 4 999998"
$RA "rpt cmd 999999 ilink 3 999999"
$RA "rpt cmd 999999 ilink 1 12345"
$RA "call drop 12345"
$RA "rpt fun 999999 *55"
stop_b
finish
