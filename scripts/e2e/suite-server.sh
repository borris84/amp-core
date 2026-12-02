#!/bin/bash
# amp-server: the same stats reporting and local command socket as the hub
# and the parrot (see suite-stats.sh and suite-control.sh). The server is 
# started with a configuration file, and the node number comes from it.
. /e2e/common.sh
if [ ! -x $SERVER ]; then echo "amp-server isn't built, skipping"; exit 0; fi
export AMP_IAX_PORT=4570
CALLERS=$W/bin/stream-callers-test
SOCK=/tmp/e2e/server.sock
RX="$W/bin/amp-rx -s $SOCK"
SLOG=/tmp/e2e/server-stats.log
mkdir -p /tmp/e2e
rm -f $SOCK $SLOG
python3 /e2e/stats-stub.py 8098 $SLOG &
STUB_PID=$!
sleep 1

# The server takes calls from users in this file (its other callers are validated 
# against the ASL registry, which needs the network)
echo "tester secret" > /tmp/e2e/auth.txt
export STREAM_CALLERS_USER=tester STREAM_CALLERS_SECRET=secret
cat > /tmp/e2e/server.json <<JSON
{ "node": "999999", "password": "xxx", "iaxPort": "4570", "authFile": "/tmp/e2e/auth.txt",
  "aslRegUrl": "http://127.0.0.1:9/", "aslStatUrl": "http://127.0.0.1:8098/uhandler.php",
  "aslStatIntervalSec": 10 }
JSON
cat > /tmp/e2e/run-server.sh <<RUN
#!/bin/bash
cd /tmp/e2e
exec $SERVER --config /tmp/e2e/server.json --httpport 0 --iaxport 4570 --controlsocket $SOCK
RUN
chmod +x /tmp/e2e/run-server.sh

var() { $RX "rpt show variables 999999" | sed -n "s/^   $1=//p"; }
expect() {
    if [ "$2" = "$3" ]; then echo "  ok   $1 = '$2'"; else echo "  FAIL $1 = '$2' (want '$3')"; fail; fi
}

start_node /tmp/e2e/run-server.sh
sleep 8
head -c 1500 $LOG/node.log | grep -iE "control|socket|error|fail" | head -5
[ -S $SOCK ] && echo "  ok   the socket is there" || { echo "  FAIL no socket"; tail -20 $LOG/node.log; fail; }
echo "---- idle"
$RX "rpt show variables 999999"
expect RPT_NUMLINKS "$(var RPT_NUMLINKS)" 0
expect "wrong node" "$($RX rpt show variables 12345)" "Unknown node number 12345."

echo "---- two callers talk together (10 s), we look while they do"
STREAM_CALLERS_TALK_SEC=10 $CALLERS 127.0.0.1:4570/999999 18 500,700 0.2 > $LOG/callers.log 2>&1 &
CP=$!
for i in $(seq 1 60); do
    [ "$(var RPT_NUMLINKS)" = "2" ] && [ "$(var RPT_RXKEYED)" = "1" ] && break
    sleep 0.5
done
$RX "rpt show variables 999999"
expect RPT_NUMLINKS "$(var RPT_NUMLINKS)" 2
expect RPT_RXKEYED "$(var RPT_RXKEYED)" 1
expect RPT_LINKS "$(var RPT_LINKS)" "2,T1001,T1002"
expect RPT_ALINKS "$(var RPT_ALINKS)" "2,1001TK,1002TK"
wait $CP
sleep 2
echo "---- after"
expect RPT_RXKEYED "$(var RPT_RXKEYED)" 0
expect RPT_ALINKS "$(var RPT_ALINKS)" "2,1001TU,1002TU"
S=$($RX "rpt stats 999999")
echo "$S" | grep -E "Keyups|TX time|Kerchunks"
echo "$S" | grep -q "Keyups since system initialization\.*: 2$" && echo "  ok   2 keyups" || { echo "  FAIL keyups"; fail; }
echo "$S" | grep -qE "TX time since system initialization\.*: 00:00:(19|20|21):[0-9]+$" && echo "  ok   TX time about 20 s" || { echo "  FAIL TX time"; fail; }

echo "---- what was reported to the stats server (full reports every 10 s)"
for i in $(seq 1 40); do
    python3 /e2e/stats-check.py report $SLOG totalkeyups=2:2 totaltxtime=19:21 keyed=0:0 > /dev/null 2>&1 && break
    sleep 1
done
python3 /e2e/stats-check.py report $SLOG totalkeyups=2:2 totaltxtime=19:21 totalkerchunks=0:0 \
    keyed=0:0 nodes=has:T1001 nodes=has:T1002 || fail
python3 /e2e/stats-check.py keyposts $SLOG 120 || fail
finish
