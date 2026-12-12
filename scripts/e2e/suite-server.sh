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

echo "==== Icecast: two streams from the configuration file (48 kHz stereo and 8 kHz/16 kbps)"
stop_node
# A real Icecast server
ICE=/tmp/e2e/ice
mkdir -p $ICE && chmod 777 $ICE /tmp/e2e
cat > $ICE/icecast.xml <<XML
<icecast>
  <limits><clients>50</clients><sources>10</sources><burst-size>0</burst-size></limits>
  <authentication><source-password>srcpw</source-password><relay-password>r</relay-password>
    <admin-user>admin</admin-user><admin-password>adminpw</admin-password></authentication>
  <hostname>localhost</hostname>
  <listen-socket><port>8000</port><bind-address>127.0.0.1</bind-address></listen-socket>
  <paths><basedir>/usr/share/icecast2</basedir><logdir>$ICE</logdir>
    <webroot>/usr/share/icecast2/web</webroot><adminroot>/usr/share/icecast2/admin</adminroot></paths>
  <logging><accesslog>access.log</accesslog><errorlog>error.log</errorlog><loglevel>3</loglevel></logging>
  <security><chroot>0</chroot><changeowner><user>nobody</user><group>nogroup</group></changeowner></security>
</icecast>
XML
icecast2 -c $ICE/icecast.xml > $ICE/stdout.log 2>&1 &
ICE_PID=$!
for i in $(seq 1 20); do curl -s -o /dev/null http://127.0.0.1:8000/status-json.xsl && break; sleep 0.5; done
cat > /tmp/e2e/server.json <<JSON
{ "node": "999999", "password": "xxx", "iaxPort": "4570", "authFile": "/tmp/e2e/auth.txt",
  "aslRegUrl": "http://127.0.0.1:9/", "aslStatUrl": "http://127.0.0.1:8098/uhandler.php",
  "icecast1Host": "127.0.0.1", "icecast1Mount": "/srv-hi.mp3", "icecast1Password": "srcpw",
  "icecast1Channels": "2", "icecast1Bitrate": "128", "icecast1Name": "From the config file",
  "icecast2Host": "127.0.0.1", "icecast2Mount": "/srv-bc.mp3", "icecast2Password": "srcpw",
  "icecast2Rate": "8000", "icecast2Bitrate": "16" }
JSON
start_node /tmp/e2e/run-server.sh
for i in $(seq 1 40); do
    [ "$(curl -s http://127.0.0.1:8000/status-json.xsl | grep -o '"listenurl"' | wc -l)" -ge 2 ] && break
    sleep 0.5
done
grep "Icecast" $LOG/node.log | head -5
[ "$(curl -s http://127.0.0.1:8000/status-json.xsl | grep -o '"listenurl"' | wc -l)" -ge 2 ] && echo "  ok   both streams are up" || { echo "  FAIL streams didn't come up"; fail; }
rm -f $LOG/srv-hi.mp3 $LOG/srv-bc.mp3
curl -s --max-time 40 http://127.0.0.1:8000/srv-hi.mp3 -o $LOG/srv-hi.mp3 &
curl -s --max-time 40 http://127.0.0.1:8000/srv-bc.mp3 -o $LOG/srv-bc.mp3 &
$CALLERS 127.0.0.1:4570/999999 8 500,700,900 0.3 > $LOG/callers.log 2>&1 || { tail -3 $LOG/callers.log; fail; }
sleep 1; pkill -f "curl -s --max-time 40" 2>/dev/null; sleep 1
python3 /e2e/stream-check.py header $LOG/srv-hi.mp3 48000 128 2 || fail
python3 /e2e/stream-check.py tones $LOG/srv-hi.mp3 stereo 500,700,900 || fail
python3 /e2e/stream-check.py header $LOG/srv-bc.mp3 8000 16 1 || fail
python3 /e2e/stream-check.py tones $LOG/srv-bc.mp3 mono 500,700,900 || fail
kill -9 $ICE_PID 2>/dev/null

echo "---- CODEC priority: Opus first by default, slin48 only when it is listed"
T="iax:tester@127.0.0.1:4570/999999,secret"
codec_call() {  # codec
    $CALL "$T" $1 0 3 tones > $LOG/ct.log 2>&1 && grep -q "^PASS" $LOG/ct.log \
        && echo "  ok   a call with $1" || { echo "  FAIL a call with $1"; tail -5 $LOG/ct.log; fail; }
}
cat > /tmp/e2e/server.json <<JSON
{ "node": "999999", "password": "xxx", "iaxPort": "4570", "authFile": "/tmp/e2e/auth.txt",
  "aslRegUrl": "http://127.0.0.1:9/", "aslStatUrl": "http://127.0.0.1:9/uhandler.php" }
JSON
start_node /tmp/e2e/run-server.sh
sleep 3
grep -q "CODECs offered, in order: opus,slin16,slin8,ulaw,g726" $LOG/node.log \
    && echo "  ok   the default is opus,slin16,slin8,ulaw,g726" || { echo "  FAIL default order"; grep "CODEC" $LOG/node.log; fail; }
codec_call opus
codec_call slin16
codec_call ulaw
# An old file with the 48K linear switch on: it goes after Opus
cat > /tmp/e2e/server.json <<JSON
{ "node": "999999", "password": "xxx", "iaxPort": "4570", "authFile": "/tmp/e2e/auth.txt",
  "aslRegUrl": "http://127.0.0.1:9/", "aslStatUrl": "http://127.0.0.1:9/uhandler.php",
  "codecSlin48": "1", "codecG722": "1" }
JSON
start_node /tmp/e2e/run-server.sh
sleep 3
grep -q "CODECs offered, in order: opus,slin48,slin16,g722,slin8,ulaw,g726" $LOG/node.log \
    && echo "  ok   an old file's switches are kept, Opus first" || { echo "  FAIL old switches"; grep "CODEC" $LOG/node.log; fail; }
codec_call slin48
codec_call g722
# A list of one's own (as the web page saves it): no Opus, G.722 first
cat > /tmp/e2e/server.json <<JSON
{ "node": "999999", "password": "xxx", "iaxPort": "4570", "authFile": "/tmp/e2e/auth.txt",
  "aslRegUrl": "http://127.0.0.1:9/", "aslStatUrl": "http://127.0.0.1:9/uhandler.php",
  "codecPriority": "g722,slin16,ulaw" }
JSON
start_node /tmp/e2e/run-server.sh
sleep 3
grep -q "CODECs offered, in order: g722,slin16,ulaw,slin8,g726" $LOG/node.log \
    && echo "  ok   codecPriority g722,slin16,ulaw" || { echo "  FAIL own list"; grep "CODEC" $LOG/node.log; fail; }
$CALL "$T" opus 0 3 tones > $LOG/ct.log 2>&1
# (the caller's own order comes next: slin16 before G.722)
grep -q "Requested CODEC 400000000, A 8000" $LOG/ct.log \
    && echo "  ok   Opus asked for, not given (it is off)" || { echo "  FAIL opus off"; grep "Requested" $LOG/ct.log; fail; }

echo "---- CODEC priority on the web page (keyboard, screen reader, Save)"
cat > /tmp/e2e/server.json <<JSON
{ "node": "999999", "password": "xxx", "iaxPort": "4570", "authFile": "/tmp/e2e/auth.txt",
  "aslRegUrl": "http://127.0.0.1:9/", "aslStatUrl": "http://127.0.0.1:9/uhandler.php" }
JSON
cat > /tmp/e2e/run-server-ui.sh <<RUN
#!/bin/bash
cd /tmp/e2e
exec $SERVER --config /tmp/e2e/server.json --httpport 8081 --iaxport 4570 --controlsocket OFF
RUN
chmod +x /tmp/e2e/run-server-ui.sh
start_node /tmp/e2e/run-server-ui.sh
sleep 3
python3 /e2e/codec-ui-check.py http://127.0.0.1:8081 $LOG/codec-shots || fail
sleep 3
grep -q "CODECs offered, in order: opus,slin48,slin16,slin8,ulaw,g726" $LOG/node.log \
    && echo "  ok   the server uses what was saved" || { echo "  FAIL saved list not used"; grep "CODEC" $LOG/node.log; fail; }
grep -q '"codecPriority": *"opus,slin48,slin16,slin8,ulaw,g726"' /tmp/e2e/server.json \
    && echo "  ok   and it is in the file" || { echo "  FAIL not in the file"; cat /tmp/e2e/server.json; fail; }
finish
