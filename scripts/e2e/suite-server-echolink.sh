#!/bin/bash
# EchoLink on amp-server: the radio's node is 999999, EchoLink's own node 1999, always
# linked to it (an in-process link). A stand-in directory; test stations at their own
# loopback addresses; the lists file has 3333333 on the denylist.
#   K1AAA (500 Hz) talks 3-6 s; K2BBB listens; K3CCC is refused (denylist)
#   An IAX caller on 999999 (1000 Hz) talks a short burst at 7 s, then 9-12 s
# Then the web page saves the configuration: what isn't on the page stays in the file.
. /e2e/common.sh
if [ ! -x $SERVER ]; then echo "amp-server isn't built, skipping"; exit 0; fi
CALLERS=$W/bin/stream-callers-test
ST=$W/bin/echolink-station-test
SOCK=/tmp/e2e/server-el.sock
RX="$W/bin/amp-rx -s $SOCK"
mkdir -p /tmp/e2e
rm -f $SOCK /tmp/e2e/el-dir.log
echo "tester secret" > /tmp/e2e/auth.txt
export STREAM_CALLERS_USER=tester STREAM_CALLERS_SECRET=secret
cat > /tmp/e2e/el-stations.txt <<TXT
N0SRV-L|999002|127.0.0.1|Test server
K1AAA|111111|127.0.0.2|Station one
K2BBB|222222|127.0.0.3|Station two
K3CCC|333333|127.0.0.4|Denied station
TXT
# The node's lists are for IAX callers (they deny K2BBB's number: no matter); EchoLink's
# node has its own
echo '{"denylist": {"3222222": "the IAX lists"}}' > /tmp/e2e/srv-lists.json
echo '{"denylist": {"3333333": "test"}}' > /tmp/e2e/srv-el-lists.json
python3 /e2e/echolink-dir-stub.py 5200 /tmp/e2e/el-stations.txt /tmp/e2e/el-dir.log &
STUB_PID=$!
cat > /tmp/e2e/server-el.json <<JSON
{ "node": "999999", "password": "xxx", "iaxPort": "4570", "authFile": "/tmp/e2e/auth.txt",
  "aslRegUrl": "http://127.0.0.1:9/", "aslStatUrl": "http://127.0.0.1:9/",
  "handAdded": "keep me",
  "echolinkEnable": "ON", "echolinkNode": "1999", "echolinkCall": "N0SRV-L",
  "echolinkPassword": "pw", "echolinkLocation": "Test server", "echolinkInfo": "Test server info",
  "echolinkMax": "3" }
JSON
cat > /tmp/e2e/run-server-el.sh <<RUN
#!/bin/bash
cd /tmp/e2e
export AMP_LISTS_FILE=/tmp/e2e/srv-lists.json AMP_ECHOLINK_LISTS_FILE=/tmp/e2e/srv-el-lists.json AMP_ECHOLINK_SERVERS=127.0.0.1 AMP_ECHOLINK_BIND=127.0.0.1
exec $SERVER --config /tmp/e2e/server-el.json --httpport 8091 --iaxport 4570 --controlsocket $SOCK
RUN
chmod +x /tmp/e2e/run-server-el.sh

start_node /tmp/e2e/run-server-el.sh
for i in $(seq 1 40); do grep -q "stations in the directory" $LOG/node.log && break; sleep 0.25; done
grep -oE "EchoLink: .*|Local link .*" $LOG/node.log | sed 's/^/  log: /'
grep -q "lN0SRV-L||pw/ONLINE3.38(..:..)/Test server \[0/3\]/" /tmp/e2e/el-dir.log \
    && echo "  ok   logged in to the directory" || { echo "  FAIL"; cat /tmp/e2e/el-dir.log; fail; }
$RX "rpt show variables 999999" | grep -q "RPT_LINKS=1,T1999" \
    && echo "  ok   EchoLink's node 1999 is linked to 999999" || { echo "  FAIL"; $RX "rpt show variables 999999"; fail; }
$RX "database show denylist/1999" | grep -q "/denylist/1999/3333333" && ! $RX "database show denylist/1999" | grep -q 3222222 \
    && $RX "database show denylist/999999" | grep -q "/denylist/999999/3222222" \
    && echo "  ok   each node has its own lists" || { echo "  FAIL"; $RX "database show denylist/1999"; $RX "database show denylist/999999"; fail; }
$RX "rpt stats 1999" | head -1 | grep -q "NODE 1999 STATISTICS" && echo "  ok   EchoLink's node answers commands of its own" || { echo "  FAIL"; $RX "rpt stats 1999"; fail; }

STREAM_CALLERS_RX_BUCKET_MS=500 STREAM_CALLERS_ALLOW_END=1 \
    STREAM_CALLERS_SCRIPT="0:1:talk=off,0:2:talk=off,7:1:talk=on,7.33:1:talk=off,9:1:talk=on,12:1:talk=off" \
    $CALLERS 127.0.0.1:4570/999999 15 1000,500 0.2 > $LOG/iax.log 2>&1 &
CP=$!
for i in $(seq 1 60); do grep -q "All calls up" $LOG/iax.log && break; sleep 0.2; done
T0=$(date +%s.%N)
at() { local d=$(echo "$1 - ($(date +%s.%N) - $T0)" | bc); [ "${d:0:1}" != "-" ] && sleep $d; }
export TONES=500,700,1000
$ST 127.0.0.2 127.0.0.1 K1AAA 15 500 "0.5:connect,3:talk=on,6:talk=off" > $LOG/k1.log 2>&1 &
$ST 127.0.0.3 127.0.0.1 K2BBB 22 700 "0.5:connect" > $LOG/k2.log 2>&1 &
$ST 127.0.0.4 127.0.0.1 K3CCC 5 900 "0.5:connect" > $LOG/k3.log 2>&1 &

at 2.5
$RX "echolink status" | tee $LOG/out.log
grep -q "^3111111 K1AAA" $LOG/out.log && grep -q "^3222222 K2BBB" $LOG/out.log \
    && echo "  ok   K1AAA and K2BBB are connected (the IAX denylist has 3222222: no matter)" || { echo "  FAIL"; fail; }
grep -q BYE $LOG/k3.log && grep -q "K3CCC (3333333) refused: on the denylist" $LOG/node.log \
    && echo "  ok   K3CCC refused (the denylist)" || { echo "  FAIL"; fail; }
wait $CP
echo "==== A connected station put on EchoLink's denylist is dropped"
$RX "database put denylist/1999 K2BBB enough" > /dev/null
sleep 1.5
$RX "echolink status" | grep -q K2BBB && { echo "  FAIL still there"; fail; } || echo "  ok   K2BBB is gone"
grep -q "K2BBB (3222222) disconnected: the lists don't let it in any more: on the denylist" $LOG/node.log \
    && grep -q BYE $LOG/k2.log && echo "  ok   and was told goodbye" || { echo "  FAIL"; fail; }
sleep 1

python3 - $LOG/iax.log $LOG/k1.log $LOG/k2.log <<'PY' || fail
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
        iax[int(p[1]) / 1000.0] = dict(zip([1000, 500, "all"], map(float, p[3:])))
k1, k2 = station(sys.argv[2]), station(sys.argv[3])
def level(rx, hz, t0, t1):
    v = [x[hz] for t, x in rx.items() if t0 <= t < t1]
    return max(v) if v else -120.0
failed = False
def check(ok, msg):
    global failed
    print(("  ok   " if ok else "  FAIL ") + msg); failed |= not ok
l = level(iax, 500, 3.5, 6);  check(l > -30, "the IAX caller on 999999 hears K1AAA (%.0f dB)" % l)
l = level(k2, 500, 3.5, 6);   check(l > -30, "K2BBB hears K1AAA (%.0f dB)" % l)
l = level(k1, 500, 3.5, 6);   check(l < -50, "K1AAA doesn't hear itself (%.0f dB)" % l)
l = level(k1, 1000, 9.5, 12); check(l > -20, "K1AAA hears the IAX caller at full level (%.0f dB)" % l)
l = level(k2, 1000, 9.5, 12); check(l > -20, "and so does K2BBB (%.0f dB)" % l)
sys.exit(1 if failed else 0)
PY

echo "==== The web page saves the configuration"
curl -s -X POST -d '{"node": "999999", "password": "xxx", "iaxPort": "4570", "authFile": "/tmp/e2e/auth.txt", "echolinkEnable": "ON", "echolinkNode": "1999", "echolinkCall": "N0SRV-L", "echolinkPassword": "pw", "echolinkLocation": "Moved", "echolinkInfo": "Test server info", "echolinkMax": "3"}' \
    http://127.0.0.1:8091/config-save > /dev/null
grep -q '"handAdded": "keep me"' /tmp/e2e/server-el.json && grep -q '"aslRegUrl"' /tmp/e2e/server-el.json \
    && echo "  ok   what isn't on the page stays in the file" || { echo "  FAIL"; cat /tmp/e2e/server-el.json; fail; }
for i in $(seq 1 40); do grep -q "/Moved \[" /tmp/e2e/el-dir.log && break; sleep 0.25; done
grep -q "lN0SRV-L||pw/ONLINE3.38(..:..)/Moved \[0/3\]/" /tmp/e2e/el-dir.log \
    && echo "  ok   a new location goes to the directory without a restart" || { echo "  FAIL"; cat /tmp/e2e/el-dir.log; fail; }
finish
