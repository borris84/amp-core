#!/bin/bash
# Icecast streaming from the parrot and the hub, against a real Icecast server:
#  - several streams at once (48 kHz stereo, 48 kHz mono, 8 kHz/16 kbps for 
#    Broadcastify), each in the right MP3 format
#  - stereo placement of the calls, and the limiter
#  - a server that isn't there yet, one that goes away and comes back, a wrong 
#    password: all quiet, and the stream comes up when it can
. /e2e/common.sh
export AMP_IAX_PORT=4570 AMP_HTTP_PORT=0 AMP_NET_TEST_BIND_ADDR4=0.0.0.0
export AMP_PARROT_SESSION_LIMIT_SEC=0
CALLERS=$W/bin/stream-callers-test
CHECK="python3 /e2e/stream-check.py"
ICE=/tmp/e2e/ice
ICE_PID=""
TONES=500,700,900,1100,1300,1500,1700
mkdir -p $ICE && chmod 777 $ICE /tmp/e2e

cat > $ICE/icecast.xml <<XML
<icecast>
  <limits><clients>50</clients><sources>10</sources><burst-size>0</burst-size></limits>
  <authentication>
    <source-password>srcpw</source-password><relay-password>relaypw</relay-password>
    <admin-user>admin</admin-user><admin-password>adminpw</admin-password>
  </authentication>
  <hostname>localhost</hostname>
  <listen-socket><port>8000</port><bind-address>127.0.0.1</bind-address></listen-socket>
  <paths>
    <basedir>/usr/share/icecast2</basedir><logdir>$ICE</logdir>
    <webroot>/usr/share/icecast2/web</webroot><adminroot>/usr/share/icecast2/admin</adminroot>
  </paths>
  <logging><accesslog>access.log</accesslog><errorlog>error.log</errorlog><loglevel>3</loglevel></logging>
  <security><chroot>0</chroot><changeowner><user>nobody</user><group>nogroup</group></changeowner></security>
</icecast>
XML

start_icecast() {
    icecast2 -c $ICE/icecast.xml > $ICE/stdout.log 2>&1 &
    ICE_PID=$!
    for i in $(seq 1 20); do
        curl -s -o /dev/null http://127.0.0.1:8000/status-json.xsl && return 0
        sleep 0.5
    done
    echo "Icecast didn't start"; cat $ICE/stdout.log $ICE/error.log 2>/dev/null | tail; fail
}
stop_icecast() {
    [ -n "$ICE_PID" ] && kill -9 $ICE_PID 2>/dev/null
    wait $ICE_PID 2>/dev/null
    ICE_PID=""
}
mounts_up() {  # number of mounts the server has a source on
    curl -s http://127.0.0.1:8000/status-json.xsl | grep -o '"listenurl"' | wc -l
}
wait_mounts() {  # count, timeout seconds
    for i in $(seq 1 $(($2 * 2))); do
        [ "$(mounts_up)" -ge "$1" ] && return 0
        sleep 0.5
    done
    echo "only $(mounts_up) of $1 mounts came up in $2 s"; return 1
}
count() { grep -c "$1" $LOG/node.log; }
finish_suite() { stop_icecast; finish; }

# One 48 kHz stereo stream to the home server, one 48 kHz mono, and one for
# Broadcastify: 16 kbps mono MP3 at 8 kHz
streams() {  # prefix
    local p=$1
    echo AMP_ICECAST_1_HOST=127.0.0.1 AMP_ICECAST_1_PASSWORD=srcpw AMP_ICECAST_1_MOUNT=/hi.mp3 \
         AMP_ICECAST_1_CHANNELS=2 AMP_ICECAST_1_BITRATE=128 AMP_ICECAST_1_NAME=${p}-hi \
         AMP_ICECAST_2_HOST=127.0.0.1 AMP_ICECAST_2_PASSWORD=srcpw AMP_ICECAST_2_MOUNT=/mono.mp3 \
         AMP_ICECAST_2_CHANNELS=1 AMP_ICECAST_2_BITRATE=64 \
         AMP_ICECAST_3_HOST=127.0.0.1 AMP_ICECAST_3_PASSWORD=srcpw AMP_ICECAST_3_MOUNT=/bc.mp3 \
         AMP_ICECAST_3_RATE=8000 AMP_ICECAST_3_CHANNELS=1 AMP_ICECAST_3_BITRATE=16
}

# Runs the callers and captures all three streams. 
capture() {  # target node, tones, amplitude
    rm -f $LOG/hi.mp3 $LOG/mono.mp3 $LOG/bc.mp3
    for m in hi mono bc; do
        curl -s --max-time 90 http://127.0.0.1:8000/$m.mp3 -o $LOG/$m.mp3 &
    done
    $CALLERS 127.0.0.1:4570/999999 8 $2 $3 > $LOG/callers.log 2>&1
    local rc=$?
    grep -E "^(callers done|FAIL)" $LOG/callers.log
    sleep 1
    pkill -f "curl -s --max-time 90" 2>/dev/null
    sleep 1
    return $rc
}

echo "==== 1. Parrot, server not running yet"
# (the callers talk while they are greeted: that is streamed only with
# AMP_PARROT_STREAM_GREETINGS=ON, see 10)
start_node $PARROT AMP_PARROT_STREAM_GREETINGS=ON $(streams parrot)
sleep 5
echo "server down 5 s: $(count "can't connect") can't-connect lines (want 3, one per stream)"
[ "$(count "can't connect")" -eq 3 ] || fail
echo "---- no server: the parrot keeps working"
start_icecast
echo "---- server up: the streams find it"
wait_mounts 3 45 || fail
echo "connected lines: $(count ": connected to")"
[ "$(count ": connected to")" -eq 3 ] || fail

echo "==== 2. Parrot: 7 calls, tones at $TONES Hz (amplitude 0.3: the sum is over full scale)"
capture parrot $TONES 0.3 || fail
echo "---- hi.mp3: 48 kHz stereo 128 kbps"
$CHECK header $LOG/hi.mp3 48000 128 2 || fail
$CHECK tones $LOG/hi.mp3 stereo $TONES peak || fail
echo "---- mono.mp3: 48 kHz mono 64 kbps"
$CHECK header $LOG/mono.mp3 48000 64 1 || fail
$CHECK tones $LOG/mono.mp3 mono $TONES peak || fail
echo "---- bc.mp3: Broadcastify, 8 kHz mono 16 kbps"
$CHECK header $LOG/bc.mp3 8000 16 1 || fail
$CHECK tones $LOG/bc.mp3 mono $TONES || fail
echo "---- the server's view"
curl -s http://127.0.0.1:8000/status-json.xsl | python3 -c "
import json,sys
src = json.load(sys.stdin)['icestats']['source']
src = src if isinstance(src, list) else [src]
for s in sorted(src, key=lambda s: s['listenurl']):
    print(s['listenurl'].split('8000')[1], s.get('server_type'), s.get('server_name'))
"

echo "==== 3. Server goes away and comes back"
LOST0=$(count "connection lost"); CONN0=$(count ": connected to"); CC0=$(count "can't connect")
stop_icecast
sleep 6
echo "lost: $(( $(count "connection lost") - LOST0 )) (want 3); can't-connect lines added: $(( $(count "can't connect") - CC0 )) (want 0)"
[ $(( $(count "connection lost") - LOST0 )) -eq 3 ] || fail
[ $(( $(count "can't connect") - CC0 )) -eq 0 ] || fail
start_icecast
wait_mounts 3 45 || fail
sleep 1
echo "reconnected: $(( $(count ": connected to") - CONN0 )) (want 3)"
[ $(( $(count ": connected to") - CONN0 )) -eq 3 ] || fail
echo "---- and it still carries audio (restart the parrot first: the calls above never hung up, and they keep their places)"
start_node $PARROT AMP_PARROT_STREAM_GREETINGS=ON $(streams parrot)
wait_mounts 3 45 || fail
capture parrot 700,900 0.2 || fail
$CHECK tones $LOG/hi.mp3 stereo 700,900 || fail
echo "total Icecast lines in the log: $(grep -c "Icecast" $LOG/node.log) (quiet: want under 30)"
[ "$(grep -c "Icecast" $LOG/node.log)" -lt 30 ] || fail
stop_node

echo "==== 4. Wrong password: one line, no crash"
stop_icecast
start_icecast
start_node $PARROT AMP_ICECAST_1_HOST=127.0.0.1 AMP_ICECAST_1_PASSWORD=wrong AMP_ICECAST_1_MOUNT=/bad.mp3
sleep 14
echo "can't-connect lines: $(count "can't connect") (want 1)"; grep "can't connect" $LOG/node.log | head -2
[ "$(count "can't connect")" -eq 1 ] || fail
[ "$(mounts_up)" -eq 0 ] || fail
kill -0 $NODE_PID 2>/dev/null && echo "parrot still running" || { echo "parrot died"; fail; }
stop_node

echo "==== 5. Bad settings are reported and skipped, the rest still run"
start_node $PARROT AMP_ICECAST_1_HOST=127.0.0.1 AMP_ICECAST_1_PASSWORD=srcpw AMP_ICECAST_1_RATE=44100 \
    AMP_ICECAST_2_HOST=127.0.0.1 AMP_ICECAST_2_PASSWORD=srcpw AMP_ICECAST_2_MOUNT=/ok.mp3
grep -i "icecast" $LOG/node.log | head -4
grep -q "RATE must be" $LOG/node.log || fail
wait_mounts 1 20 || fail
stop_node

echo "==== 6. Hub: 3 calls, the first in the centre, then left and right"
start_node $HUB AMP_IAX_PORT=4570 $(streams hub)
wait_mounts 3 45 || fail
capture hub 500,700,900 0.3 || fail
$CHECK header $LOG/hi.mp3 48000 128 2 || fail
$CHECK tones $LOG/hi.mp3 stereo 500,700,900 || fail
$CHECK header $LOG/bc.mp3 8000 16 1 || fail
$CHECK tones $LOG/bc.mp3 mono 500,700,900 || fail

echo "==== 7. Hub with fixed positions: 1001 hard right, 1003 half left, 1002 not fixed (the centre)"
start_node $HUB AMP_IAX_PORT=4570 AMP_STREAM_POSITIONS="1001:100,1003:-50,506315:0" $(streams hub)
grep "Stereo positions fixed" $LOG/node.log
wait_mounts 3 45 || fail
capture hub 500,700,900 0.3 || fail
$CHECK tones $LOG/hi.mp3 stereo 500,700,900 pos=1,0,-0.5 || fail

echo "==== 8. Positions changed while the hub runs (a command, then the file by hand)"
POSFILE=/tmp/e2e/stream-pos.json
PSOCK=/tmp/e2e/stream.sock
rm -f $POSFILE
start_node $HUB AMP_IAX_PORT=4570 AMP_CONTROL_SOCKET=$PSOCK AMP_STREAM_POSITIONS_FILE=$POSFILE $(streams hub)
PRX="$W/bin/amp-rx -s $PSOCK"
$PRX "stream positions"
$PRX "stream position 1001 100"
$PRX "stream position 1003 -50"
$PRX "stream position 1003 sideways" | grep -q "should be node:position" && echo "  ok   a bad position is refused" || { echo "  FAIL"; fail; }
grep -q '"1001": 100' $POSFILE && grep -q '"1003": -50' $POSFILE && echo "  ok   saved to the file" || { echo "  FAIL"; cat $POSFILE; fail; }
wait_mounts 3 45 || fail
capture hub 500,700,900 0.3 || fail
$CHECK tones $LOG/hi.mp3 stereo 500,700,900 pos=1,0,-0.5 || fail
echo "---- the file by hand: 1001 hard left, 1003 not fixed (it takes the next free place: right)"
echo '{"positions": {"1001": -100}}' > $POSFILE
sleep 3
grep -q "Stereo positions read again from $POSFILE: 1001:-100" $LOG/node.log && echo "  ok   read again" || { echo "  FAIL"; fail; }
capture hub 500,700,900 0.3 || fail
$CHECK tones $LOG/hi.mp3 stereo 500,700,900 pos=-1,0,1 || fail
echo "---- after a restart the file is used (not AMP_STREAM_POSITIONS)"
start_node $HUB AMP_IAX_PORT=4570 AMP_CONTROL_SOCKET=$PSOCK AMP_STREAM_POSITIONS_FILE=$POSFILE \
    AMP_STREAM_POSITIONS="1001:50" $(streams hub)
$PRX "stream positions" | grep -q "1001 -100" && grep -q "AMP_STREAM_POSITIONS isn't used" $LOG/node.log \
    && echo "  ok   1001 is still at -100" || { echo "  FAIL"; $PRX "stream positions"; fail; }

echo "==== 9. The parrot's listen channel in the stream: off, then only what listeners say"
# parrot-listen-test: A (a parrot caller) says 1 kHz; listener L2 says 2 kHz for 3 s
listen_capture() {  # AMP_PARROT_LISTEN_STREAM value
    start_node $PARROT AMP_PARROT_SESSION_LIMIT_SEC=30 AMP_PARROT_LISTEN=ON \
        AMP_PARROT_LISTEN_STREAM=$1 $(streams parrot)
    wait_mounts 3 45 || fail
    rm -f $LOG/mono.mp3
    curl -s --max-time 90 http://127.0.0.1:8000/mono.mp3 -o $LOG/mono.mp3 &
    $LISTEN 127.0.0.1:4570/999999 20 > $LOG/lt.log 2>&1 || { grep -E "^(FAIL|PASS)" $LOG/lt.log; fail; }
    pkill -f "curl -s --max-time 90" 2>/dev/null
    sleep 1
}
echo "---- AMP_PARROT_LISTEN_STREAM off: the listener isn't streamed, the parrot caller is"
listen_capture OFF
$CHECK run $LOG/mono.mp3 2000 max 2.0 || fail
$CHECK run $LOG/mono.mp3 1000 min 5.0 || fail
echo "---- AMP_PARROT_LISTEN_STREAM=ON: the listener's 3 s are streamed"
listen_capture ON
$CHECK run $LOG/mono.mp3 2000 min 2.5 || fail

echo "==== 10. The parrot's greeting and goodbye aren't streamed (unless AMP_PARROT_STREAM_GREETINGS=ON)"
# One caller who talks (700 Hz, 4 s) after the greeting; the session limit then ends it
greeting_capture() {  # AMP_PARROT_STREAM_GREETINGS value
    start_node $PARROT AMP_PARROT_SESSION_LIMIT_SEC=30 AMP_PARROT_STREAM_GREETINGS=$1 $(streams parrot)
    wait_mounts 3 45 || fail
    rm -f $LOG/mono.mp3
    curl -s --max-time 100 http://127.0.0.1:8000/mono.mp3 -o $LOG/mono.mp3 &
    sleep 2
    STREAM_CALLERS_WAIT_GREETING=1 STREAM_CALLERS_TALK_SEC=4 STREAM_CALLERS_ALLOW_END=1 \
        $CALLERS 127.0.0.1:4570/999999 60 700 0.3 > $LOG/callers.log 2>&1
    grep -q "Parrot session ended" $LOG/node.log && echo "  (the session ended at the limit)" || { echo "  FAIL no goodbye"; fail; }
    sleep 4
    pkill -f "curl -s --max-time 100" 2>/dev/null
    sleep 1
}
echo "---- default: silence until the caller talks, and after the playback"
greeting_capture OFF
$CHECK edges $LOG/mono.mp3 700 quiet || fail
echo "---- AMP_PARROT_STREAM_GREETINGS=ON: the greeting and goodbye are there"
greeting_capture ON
$CHECK edges $LOG/mono.mp3 700 loud || fail
finish_suite
