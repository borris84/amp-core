#!/bin/bash
# USRP (as ASL3's chan_usrp, for DVSwitch): node 999999 has a USRP partner (a stand-in
# for Analog_Bridge) that sends to the hub at 32001 and is sent to at 34001; node 1999
# has one of its own, set as rpt.conf has it (127.0.0.1:34101:32101). The nodes aren't
# linked. Three IAX callers (1001-1003, 1000/500/700 Hz) are on 999999. Times are from
# when the callers are all up (the partners start then):
#   2-5 s     the partner talks (500 Hz), with DVSwitch's metadata first (JSON call
#             sign), and ends with a keyup 0 header
#   7-10 s    IAX caller 1001 talks (1000 Hz): the partner hears it, keyed, then unkeyed,
#             and is told the talker (1001: the caller sent no call sign)
#   11 s      a DTMF packet (5); 12 s a DTMF tone (7) in the audio
#   13-15 s   the partner talks and just stops (no keyup 0)
#   16-18 s   node 1999's partner talks (700 Hz): 999999's callers don't hear it, and
#             999999's partner hears nothing all along
. /e2e/common.sh
export AMP_HTTP_PORT=0 AMP_NET_TEST_BIND_ADDR4=0.0.0.0
SOCK=/tmp/e2e/usrp.sock
RX="$W/bin/amp-rx -s $SOCK"
CALLERS=$W/bin/stream-callers-test
mkdir -p /tmp/e2e

start_node $HUB AMP_IAX_PORT=4570 AMP_CONTROL_SOCKET=$SOCK \
    AMP_USRP_RXPORT=32001 AMP_USRP_TXPORT=34001 \
    AMP_NODE1_NUMBER=1999 AMP_NODE1_USRP=USRP/127.0.0.1:34101:32101 AMP_NODE1_USRP_NAME=dvswitch
for i in $(seq 1 30); do grep -q "USRP 1999" $LOG/node.log && break; sleep 0.2; done
grep -E "USRP" $LOG/node.log | sed 's/^/  log: /'

echo "==== Settings"
grep -q 'USRP 999999: "usrp", in on 127.0.0.1:32001, out to 127.0.0.1:34001$' $LOG/node.log \
    && grep -q 'USRP 999999: DTMF tones in its audio are commands: yes; the talker goes to it: yes' $LOG/node.log \
    && echo "  ok   999999: its own ports (USRP_RXPORT, USRP_TXPORT), on 127.0.0.1 only" || { echo "  FAIL"; fail; }
grep -q 'USRP 1999: "dvswitch", in on 127.0.0.1:32101, out to 127.0.0.1:34101$' $LOG/node.log \
    && echo "  ok   1999: rpt.conf's form (host:txport:rxport), its own name" || { echo "  FAIL"; fail; }

# The callers first (their times are from when they are all up), then the partners
STREAM_CALLERS_RX_BUCKET_MS=500 STREAM_CALLERS_ALLOW_END=1 \
STREAM_CALLERS_SCRIPT="0:1:talk=off,0:2:talk=off,0:3:talk=off,7:1:talk=on,10:1:talk=off" \
    $CALLERS 127.0.0.1:4570/999999 22 1000,500,700 0.2 > $LOG/iax.log 2>&1 &
CP=$!
for i in $(seq 1 60); do grep -q "All calls up" $LOG/iax.log && break; sleep 0.2; done
python3 /e2e/usrp-peer.py 34001 32001 20 \
    '2:tone=500:dur=3:info={"call":"N0DVS","name":"Bob"}' \
    '11:dtmfpkt=5' '12:dtmftone=7:dur=0.2' \
    '13:tone=500:dur=2:end=stop' > $LOG/peer.log 2>&1 &
P1=$!
python3 /e2e/usrp-peer.py 34101 32101 20 '16:tone=700:dur=2:info=N1OTH' > $LOG/peer2.log 2>&1 &
P2=$!
sleep 4
echo "==== The call (permanent, as a node's own radio: not a link)"
$RX "rpt show variables 999999" | grep "RPT_LINKS" | grep -qi "usrp" \
    && { echo "  FAIL it is in RPT_LINKS"; $RX "rpt show variables 999999"; fail; } || echo "  ok   it isn't in the links lists"
$RX "node 999999 usrp" | grep -q "Taking packets on 127.0.0.1 port 32001, sending to 127.0.0.1 (127.0.0.1) port 34001" \
    && echo "  ok   usrp tells what it is doing" || { echo "  FAIL"; $RX "node 999999 usrp"; fail; }
$RX "node 999999 usrp" | sed 's/^/  usrp: /'
wait $P1 $P2
wait $CP 2>/dev/null

echo "==== Metadata and DTMF"
grep -q "USRP 999999: talker N0DVS Bob, DMR ID 3112345, talk group 91, slot 1" $LOG/node.log \
    && echo "  ok   DVSwitch's SET_INFO is read (the JSON call sign)" || { echo "  FAIL"; grep "USRP 999999: talker" $LOG/node.log; fail; }
grep -q "USRP 999999: DTMF 5" $LOG/node.log && echo "  ok   a DTMF packet" || { echo "  FAIL"; fail; }
grep -q "USRP 999999: DTMF 7" $LOG/node.log && echo "  ok   a DTMF tone in the audio" || { echo "  FAIL"; grep DTMF $LOG/node.log; fail; }
grep -q "^BAD" $LOG/peer.log $LOG/peer2.log && { echo "  FAIL packets that aren't right:"; grep -h "^BAD" $LOG/peer*.log | head; fail; } \
    || echo "  ok   every packet from the hub is as DVSwitch has them"

echo "==== Audio"
python3 - $LOG/iax.log $LOG/peer.log $LOG/peer2.log <<'PY' || fail
import sys
off = 0.0
iax = {}
for line in open(sys.argv[1]):
    p = line.split()
    if p and p[0] == "RX" and p[2] == "1":
        iax[int(p[1]) / 1000.0 - off] = dict(zip([1000, 500, 700, "all"], map(float, p[3:])))
def peer(path):
    rx, ev = {}, []
    for line in open(path):
        p = line.split()
        if p and p[0] == "RX":
            rx[int(p[1]) / 1000.0] = dict(zip([500, 1000, "all"], map(float, p[2:])))
        elif p and p[0] in ("KEY", "UNKEY", "INFO"):
            ev.append((p[0], int(p[1]) / 1000.0, p[2] if len(p) > 2 else ""))
    return rx, ev
p1, ev1 = peer(sys.argv[2])
p2, ev2 = peer(sys.argv[3])
def level(rx, hz, t0, t1):
    v = [x[hz] for t, x in rx.items() if t0 <= t < t1]
    return max(v) if v else -120.0
failed = False
def check(ok, msg):
    global failed
    print(("  ok   " if ok else "  FAIL ") + msg); failed |= not ok
l = level(iax, 500, 2.5, 5);    check(l > -30, "the IAX caller hears the partner (%.0f dB)" % l)
l = level(iax, 500, 5.5, 6.5);  check(l < -50, "and not after its keyup 0 (%.0f dB)" % l)
l = level(p1, "all", 2.5, 5);   check(l < -60, "the partner doesn't hear itself (%.0f dB)" % l)
l = level(p1, 1000, 7.5, 10);   check(l > -25, "the partner hears the IAX caller (%.0f dB)" % l)
a = level(p1, "all", 7.5, 10)
check(l > a - 3, "a clean 1000 Hz tone, so the byte order is right (1000 Hz %.0f dB, all %.0f dB)" % (l, a))
keys = [t for e, t, _ in ev1 if e == "KEY" and 6.8 <= t < 8]
unkeys = [t for e, t, _ in ev1 if e == "UNKEY" and 9.9 <= t < 11]
check(len(keys) == 1, "it is keyed when the caller talks (%s)" % keys)
check(len(unkeys) == 1, "and unkeyed (keyup 0) when the caller stops (%s)" % unkeys)
infos = [(t, c) for e, t, c in ev1 if e == "INFO" and 6.8 <= t < 10]
check(len(infos) >= 1 and infos[0][1] == "1001" and infos[0][0] < 8.8,
    "it is told the talker within a second: the node, 1001 (%s)" % infos)
l = level(iax, 500, 13.5, 15);  check(l > -30, "the partner talks again (%.0f dB)" % l)
l = level(iax, 500, 15.6, 16.5); check(l < -50, "and just stops: it isn't heard after (%.0f dB)" % l)
l = level(iax, 700, 16, 18.5);  check(l < -60, "999999's callers don't hear 1999's partner (%.0f dB)" % l)
l = level(p1, "all", 15.5, 19); check(l < -60, "and neither does 999999's partner (%.0f dB)" % l)
check(not p2, "1999's partner hears nothing: nobody on 1999 talks (%d buckets)" % len(p2))
sys.exit(1 if failed else 0)
PY
grep -q "USRP 1999: talker N1OTH" $LOG/node.log && echo "  ok   1999's partner is 1999's (its own metadata)" || { echo "  FAIL"; fail; }
finish
