#!/bin/bash
# Sound files played to the conference (hub): amp-hub-rx "rpt playback <node> [-h] <file> ...".
# Call 1 talks (500 Hz) from 4 to 10 s, calls 2 and 3 listen. The "countdown" is 1 s of
# 700 Hz (.sln16) and the "announcement" 1.5 s of 900 Hz (a 44.1 kHz stereo .wav).
#   A  countdown -h announcement while call 1 talks: the countdown plays at once, the
#      announcement waits for call 1 to stop (and AMP_PLAYBACK_IDLE_MS).
#   B  the same with nobody talking: lead-in, countdown, announcement straight after it.
#   C  two held files (the second a 22.05 kHz .wav): back to back.
#   D  a long file, stopped part way.
. /e2e/common.sh
export AMP_IAX_PORT=4570 AMP_HTTP_PORT=0 AMP_NET_TEST_BIND_ADDR4=0.0.0.0
SOCK=/tmp/e2e/playback.sock
SOUNDS=/tmp/e2e/sounds
RX="$W/bin/amp-rx -s $SOCK"
CALLERS=$W/bin/stream-callers-test
mkdir -p $SOUNDS
rm -f $SOCK $SOUNDS/*

python3 - $SOUNDS <<'PY'
import math, struct, sys
d = sys.argv[1]
def tone(hz, rate, sec, ch=1):
    n = int(rate * sec)
    return b"".join(struct.pack("<h", int(8000 * math.sin(2 * math.pi * hz * i / rate))) * ch for i in range(n))
def wav(path, hz, rate, sec, ch):
    body = tone(hz, rate, sec, ch)
    hdr = b"RIFF" + struct.pack("<I", 36 + len(body)) + b"WAVEfmt " + struct.pack("<IHHIIHH", 16, 1, ch, rate, rate * ch * 2, ch * 2, 16)
    open(path, "wb").write(hdr + b"data" + struct.pack("<I", len(body)) + body)
open(d + "/countdown.sln16", "wb").write(tone(700, 16000, 1.0))
wav(d + "/announce.wav", 900, 44100, 1.5, 2)
wav(d + "/announce22.wav", 900, 22050, 1.5, 1)
open(d + "/long.sln", "wb").write(tone(700, 8000, 10.0))
PY
ls $SOUNDS

start_node $HUB AMP_CONTROL_SOCKET=$SOCK AMP_PLAYBACK_DIR=$SOUNDS AMP_PLAYBACK_LEAD_IN_MS=500 AMP_PLAYBACK_IDLE_MS=500

echo "==== The commands"
$RX "help" | grep -i playback
$RX "playback" | tee $LOG/out.log
grep -q "Nothing is playing" $LOG/out.log && echo "  ok   nothing playing" || { echo "  FAIL"; fail; }
$RX "rpt playback 999999 nope" | tee $LOG/out.log
grep -q "Nothing was queued" $LOG/out.log && echo "  ok   a missing file" || { echo "  FAIL"; fail; }
$RX "rpt playback 123 countdown" | tee $LOG/out.log
grep -q "Unknown node number" $LOG/out.log && echo "  ok   the wrong node" || { echo "  FAIL"; fail; }

STREAM_CALLERS_RX_BUCKET_MS=100 STREAM_CALLERS_SCRIPT="0:1:talk=off,0:2:talk=off,0:3:talk=off,4:1:talk=on,10:1:talk=off" \
    $CALLERS 127.0.0.1:4570/999999 34 500,700,900 0.2 > $LOG/callers.log 2>&1 &
CP=$!
for i in $(seq 1 60); do grep -q "All calls up" $LOG/callers.log && break; sleep 0.2; done
T0=$(date +%s.%N)
at() { sleep $(echo "$1 - ($(date +%s.%N) - $T0)" | bc); }

at 5
echo "---- A (call 1 is talking)"
$RX "rpt playback 999999 countdown -h announce" | tee $LOG/out.log
grep -q "Playing now: $SOUNDS/countdown.sln16" $LOG/out.log && grep -q "Held until the channel is clear: $SOUNDS/announce.wav" $LOG/out.log \
    && echo "  ok   queued" || { echo "  FAIL"; fail; }
at 8
$RX "playback" | tee $LOG/out.log
grep -q "Held: .*announce.wav" $LOG/out.log && echo "  ok   the announcement waits" || { echo "  FAIL"; fail; }
at 16
echo "---- B (nobody is talking)"
$RX "rpt playback 999999 countdown -h announce"
at 22
echo "---- C (two held files)"
$RX "rpt playback 999999 -h announce announce22.wav"
at 28
echo "---- D (stopped)"
$RX "rpt playback 999999 long"
at 30
$RX "playback stop" | tee $LOG/out.log
grep -q "Stopped (1 file" $LOG/out.log && echo "  ok   stopped" || { echo "  FAIL"; fail; }
wait $CP

grep "Playback:" $LOG/node.log
python3 /e2e/playback-check.py $LOG/callers.log || fail

echo "==== Not on a socket that anyone can write to"
stop_node
rm -f $SOCK
start_node $HUB AMP_CONTROL_SOCKET=$SOCK AMP_PLAYBACK_DIR=$SOUNDS AMP_CONTROL_SOCKET_MODE=666
$RX "rpt playback 999999 countdown" | tee $LOG/out.log
grep -q "can't be used" $LOG/out.log && echo "  ok   refused" || { echo "  FAIL"; fail; }
finish
