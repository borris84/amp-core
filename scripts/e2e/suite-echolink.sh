#!/bin/bash
# EchoLink (hub): node 1999 is EchoLink's own, permanently linked to the conference
# (999999). A stand-in directory knows six stations; each test station has an address
# of its own (127.0.0.2 ...), as EchoLink tells stations apart by address. At most 3.
#   K1AAA (500 Hz) connects, talks 3-6 s, sends chat at 14 s
#   K2BBB (700 Hz) connects, says goodbye at 20 s
#   K3CCC is on node 1999's denylist (3333333); K5BAD isn't in the directory: refused
#   K9OUT waits: the hub connects to it at 16 s (ilink 3 3444444)
#   K6FUL connects at 17 s, when 3 are connected: refused, it is told why
#   IAX callers on 999999: the first (1000 Hz) talks 7.0-7.33 s (a transmission that ends
#   part way into a GSM packet), then 9-12 s (a steady tone, heard at full level only if
#   the first ended on a whole packet from the call's own encoder); the others listen
. /e2e/common.sh
export AMP_HTTP_PORT=0 AMP_NET_TEST_BIND_ADDR4=0.0.0.0
SOCK=/tmp/e2e/el.sock
RX="$W/bin/amp-rx -s $SOCK"
CALLERS=$W/bin/stream-callers-test
ST=$W/bin/echolink-station-test
mkdir -p /tmp/e2e
rm -f /tmp/e2e/el-dir.log /tmp/e2e/el-links.json
cat > /tmp/e2e/el-stations.txt <<TXT
N0HUB-L|999001|127.0.0.1|Test hub
K1AAA|111111|127.0.0.2|Station one
K2BBB|222222|127.0.0.3|Station two
K3CCC|333333|127.0.0.4|Denied station
K9OUT|444444|127.0.0.5|Called station
K6FUL|666666|127.0.0.7|One too many
TXT
# EchoLink's node (1999) has lists of its own, with the allowlist policy; the
# conference's (999999) are for its IAX callers, and deny K1AAA's number (no matter)
cat > /tmp/e2e/el-lists.json <<JSON
{"denylist": {"3333333": "test"},
 "allowlist": {"K1AAA": "t", "K2BBB": "t", "3666666": "t"}}
JSON
cat > /tmp/e2e/el-iax-lists.json <<JSON
{"denylist": {"3111111": "the IAX lists"}}
JSON
python3 /e2e/echolink-dir-stub.py 5200 /tmp/e2e/el-stations.txt /tmp/e2e/el-dir.log &
STUB_PID=$!
sleep 0.5

start_node $HUB AMP_IAX_PORT=4570 AMP_CONTROL_SOCKET=$SOCK AMP_LINKS_FILE=/tmp/e2e/el-links.json \
    AMP_LISTS_FILE=/tmp/e2e/el-iax-lists.json \
    AMP_NODE1_NUMBER=1999 AMP_NODE1_LISTS_FILE=/tmp/e2e/el-lists.json AMP_NODE1_NODE_POLICY=allowlist \
    AMP_ECHOLINK_NODE=1999 AMP_ECHOLINK_CALL=N0HUB-L AMP_ECHOLINK_PASSWORD=pw \
    AMP_ECHOLINK_LOCATION="Test hub" AMP_ECHOLINK_INFO="Test hub, node 999999" \
    AMP_ECHOLINK_SERVERS=127.0.0.1 AMP_ECHOLINK_BIND=127.0.0.1 AMP_ECHOLINK_MAX=3
for i in $(seq 1 30); do grep -q "stations in the directory" $LOG/node.log && break; sleep 0.2; done
grep -oE "EchoLink: .*" $LOG/node.log | sed 's/^/  log: /'
grep -q "lN0HUB-L||pw/ONLINE3.38(..:..)/Test hub \[0/3\]/" /tmp/e2e/el-dir.log \
    && echo "  ok   logged in to the directory (ONLINE, 0 of 3)" || { echo "  FAIL"; cat /tmp/e2e/el-dir.log; fail; }

echo "==== The EchoLink node is linked to the conference (permanent, by its number alone)"
$RX "rpt cmd 999999 ilink 13 1999" > /dev/null
wait_up() { for i in $(seq 1 50); do $RX "node 999999 calls" | grep -q "^1999 " && return 0; sleep 0.2; done; return 1; }
wait_up && echo "  ok   999999 - 1999 (EchoLink's allowlist is for stations, not the hub's own node)" || { echo "  FAIL not linked"; $RX calls; fail; }
$RX "database show denylist/1999" | grep -q "/denylist/1999/3333333" && ! $RX "database show denylist/1999" | grep -q 3111111 \
    && $RX "database show denylist/999999" | grep -q "/denylist/999999/3111111" \
    && echo "  ok   each node has its own lists" || { echo "  FAIL"; $RX "database show denylist/1999"; $RX "database show denylist/999999"; fail; }

STREAM_CALLERS_RX_BUCKET_MS=500 STREAM_CALLERS_ALLOW_END=1 STREAM_CALLERS_SCRIPT="0:1:talk=off,0:2:talk=off,0:3:talk=off,7:1:talk=on,7.33:1:talk=off,9:1:talk=on,12:1:talk=off" \
    $CALLERS 127.0.0.1:4570/999999 26 1000,500,700 0.2 > $LOG/iax.log 2>&1 &
CP=$!
for i in $(seq 1 60); do grep -q "All calls up" $LOG/iax.log && break; sleep 0.2; done
T0=$(date +%s.%N)
at() { local d=$(echo "$1 - ($(date +%s.%N) - $T0)" | bc); [ "${d:0:1}" != "-" ] && sleep $d; }
export TONES=500,700,1000
$ST 127.0.0.2 127.0.0.1 K1AAA 24 500 "0.5:connect,3:talk=on,6:talk=off,14:chat=hello_from_k1aaa" > $LOG/k1.log 2>&1 &
$ST 127.0.0.3 127.0.0.1 K2BBB 24 700 "0.5:connect,20:bye" > $LOG/k2.log 2>&1 &
$ST 127.0.0.4 127.0.0.1 K3CCC 6 900 "0.5:connect" > $LOG/k3.log 2>&1 &
$ST 127.0.0.6 127.0.0.1 K5BAD 6 900 "0.5:connect" > $LOG/k5.log 2>&1 &
$ST 127.0.0.5 127.0.0.1 K9OUT 24 900 "" > $LOG/k9.log 2>&1 &
$ST 127.0.0.7 127.0.0.1 K6FUL 22 900 "17:connect" > $LOG/k6.log 2>&1 &

at 2.5
echo "==== Who got in"
$RX "echolink status" | tee $LOG/out.log
grep -q "^3111111 K1AAA 127.0.0.2" $LOG/out.log && grep -q "^3222222 K2BBB 127.0.0.3" $LOG/out.log \
    && echo "  ok   K1AAA (3111111) and K2BBB (3222222) are connected (the conference's IAX denylist has 3111111: no matter)" || { echo "  FAIL"; fail; }
$RX "node 1999 calls" | grep -cE "^3(111111|222222) " | grep -q 2 && echo "  ok   both are calls on node 1999" || { echo "  FAIL"; $RX "node 1999 calls"; fail; }
grep -q "BYE" $LOG/k3.log && grep -q "K3CCC (3333333) refused: on the denylist" $LOG/node.log \
    && echo "  ok   K3CCC refused (denylist)" || { echo "  FAIL"; fail; }
grep -q "BYE" $LOG/k5.log && grep -q "K5BAD (127.0.0.6) refused: not in the EchoLink directory" $LOG/node.log \
    && echo "  ok   K5BAD refused (not in the directory)" || { echo "  FAIL"; fail; }
grep -E "INFO \|Test hub, node 999999\|\|Stations connected:\|K(1AAA\|K2BBB|2BBB\|K1AAA)\|" $LOG/k1.log \
    && echo "  ok   the stations are shown who's connected" || { echo "  FAIL"; grep INFO $LOG/k1.log; fail; }

at 15
$RX "echolink chat hi all" > /dev/null
at 16
echo "==== Connecting out: ilink 3 3444444 on node 1999"
$RX "rpt cmd 1999 ilink 3 3444444" > /dev/null
at 18.5
$RX "echolink status" | tee $LOG/out.log
grep -q "^3444444 K9OUT 127.0.0.5 (we called)" $LOG/out.log && grep -q CONNECTED $LOG/k9.log \
    && echo "  ok   K9OUT is connected" || { echo "  FAIL"; cat $LOG/k9.log; fail; }
grep -q "BYE" $LOG/k6.log && grep -q "INFO |Sorry, all 3 connections are in use" $LOG/k6.log \
    && echo "  ok   K6FUL refused when 3 are connected, and told why" || { echo "  FAIL"; cat $LOG/k6.log; fail; }
grep -q "lN0HUB-L||pw/BUSY3.40(..:..)/Test hub \[3/3\]/" /tmp/e2e/el-dir.log \
    && echo "  ok   the directory was told BUSY (3 of 3)" || { echo "  FAIL"; cat /tmp/e2e/el-dir.log; fail; }
at 21.5
$RX "echolink status" | grep -q K2BBB && { echo "  FAIL K2BBB still there"; fail; } || echo "  ok   K2BBB is gone after its goodbye"
grep -q "K2BBB (3222222) disconnected: it said goodbye" $LOG/node.log && echo "  ok   (logged)" || { echo "  FAIL"; fail; }
echo "==== A connected station put on EchoLink's denylist (by call sign) is dropped"
$RX "database put denylist/1999 K1AAA enough" > /dev/null
sleep 1.5
$RX "echolink status" | grep -q K1AAA && { echo "  FAIL still there"; fail; } || echo "  ok   K1AAA is gone"
grep -q "K1AAA (3111111) disconnected: the lists don't let it in any more: on the denylist" $LOG/node.log \
    && awk '$0 ~ /BYE/ && $1 > 21' $LOG/k1.log | grep -q BYE && echo "  ok   it was told goodbye" || { echo "  FAIL"; fail; }
wait $CP
sleep 3

echo "==== Chat"
grep -q "CHAT K1AAA>hello from k1aaa" $LOG/k2.log && ! grep -q "CHAT K1AAA" $LOG/k1.log \
    && echo "  ok   K1AAA's chat went to K2BBB (not back to K1AAA)" || { echo "  FAIL"; grep CHAT $LOG/k*.log; fail; }
grep -q "CHAT N0HUB-L>hi all" $LOG/k1.log && grep -q "CHAT N0HUB-L>hi all" $LOG/k2.log \
    && echo "  ok   echolink chat went to both" || { echo "  FAIL"; fail; }
grep -q "EchoLink chat from K1AAA: hello from k1aaa" $LOG/node.log && grep -q "Text message from K1AAA: hello from k1aaa" $LOG/node.log && echo "  ok   chat is logged" || { echo "  FAIL"; fail; }

echo "==== Audio"
python3 - $LOG/iax.log $LOG/k1.log $LOG/k2.log $LOG/k9.log <<'PY' || fail
import sys
def station(path):
    rx = {}
    for line in open(path):
        p = line.split()
        if p and p[0] == "RX":
            rx[int(p[1]) / 1000.0] = dict(zip([500, 700, 1000, "all"], map(float, p[2:])))
    return rx
iax = {}
for line in open(sys.argv[1]):
    p = line.split()
    if p and p[0] == "RX" and p[2] == "1":
        iax[int(p[1]) / 1000.0] = dict(zip([1000, 500, 700, "all"], map(float, p[3:])))
k1, k2, k9 = station(sys.argv[2]), station(sys.argv[3]), station(sys.argv[4])
def level(rx, hz, t0, t1):
    v = [x[hz] for t, x in rx.items() if t0 <= t < t1]
    return max(v) if v else -120.0
failed = False
def check(ok, msg):
    global failed
    print(("  ok   " if ok else "  FAIL ") + msg); failed |= not ok
l = level(k2, 500, 3.5, 6);   check(l > -30, "K2BBB hears K1AAA (%.0f dB)" % l)
l = level(iax, 500, 3.5, 6);  check(l > -30, "the IAX caller on the conference hears K1AAA (%.0f dB)" % l)
l = level(k1, 500, 3.5, 6);   check(l < -50, "K1AAA doesn't hear itself (%.0f dB)" % l)
# (after a short transmission: a GSM decoder out of step hears a steady tone 25 dB down)
l = level(k1, 1000, 9.5, 12); check(l > -20, "K1AAA hears the IAX caller, at full level (%.0f dB)" % l)
l = level(k2, 1000, 9.5, 12); check(l > -20, "and so does K2BBB (%.0f dB)" % l)
l = level(k1, "all", 0, 3);   check(l < -60, "nothing is sent while nobody talks (%.0f dB)" % l)
sys.exit(1 if failed else 0)
PY
finish
