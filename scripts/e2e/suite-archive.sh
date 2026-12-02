#!/bin/bash
# The optional archive of the audio that callers send to the parrot: off unless
# it's turned on, a WAV file for each transmission at the caller's CODEC rate
# (not the 48 kHz inside the program), named with the time and the caller's node,
# and nothing of what the parrot plays back.
. /e2e/common.sh
export AMP_IAX_PORT=4570 AMP_HTTP_PORT=0 AMP_NET_TEST_BIND_ADDR4=0.0.0.0
export AMP_PARROT_SESSION_LIMIT_SEC=0 AMP_CODEC_SLIN48=ON AMP_CODEC_G722=ON AMP_CODEC_OPUS=ON
CALLERS=$W/bin/stream-callers-test
ARCH=/tmp/e2e/archive/deep/er
WAV="python3 /e2e/wav-check.py"
PORT=4900
rm -rf /tmp/e2e/archive /tmp/e2e/archive-off

# talk <codec> <bursts>: a caller that sends a 500 Hz tone for 4 s, <bursts> times
talk() {
    PORT=$((PORT + 10))
    STREAM_CALLERS_PORT_BASE=$PORT STREAM_CALLERS_CODEC=$1 STREAM_CALLERS_TALK_SEC=4 \
        STREAM_CALLERS_TALK_REPEAT=$2 STREAM_CALLERS_ALLOW_END=1 \
        $CALLERS 127.0.0.1:4570/999999 $((4 + 7 * $2)) 500 0.2 > $LOG/callers.log 2>&1
    sleep 1
}

echo "==== 1. Off by default"
start_node $PARROT AMP_PARROT_ARCHIVE_DIR=/tmp/e2e/archive-off
talk slin16 1
[ ! -e /tmp/e2e/archive-off ] && echo "  ok   nothing is made when it's not turned on" || { echo "  FAIL a folder was made"; fail; }
[ ! -e /var/lib/asl-parrot/archive ] && echo "  ok   (and not in the default place)" || { echo "  FAIL"; fail; }
stop_node

echo "==== 2. On: a file for each of two transmissions in one call, at 16 kHz"
start_node $PARROT AMP_PARROT_ARCHIVE=ON AMP_PARROT_ARCHIVE_DIR=$ARCH
grep "Archiving" $LOG/node.log | head -2
talk slin16 2
ls -l $ARCH | tail -n +2
$WAV $ARCH 1001 16000 2 4.0 500 || fail

echo "==== 3. At the rate of each CODEC"
rm -f $ARCH/*.wav
for c in "ulaw 8000" "slin8 8000" "g722 16000" "slin48 48000" "opus 48000"; do
    set -- $c
    echo "---- $1 ($2 Hz)"
    talk $1 1
    $WAV $ARCH 1001 $2 1 4.0 500 || fail
    rm -f $ARCH/*.wav
done

echo "==== 4. What the parrot says is not in the archive (the caller waits for the greeting and the playback)"
stop_node
start_node $PARROT AMP_PARROT_ARCHIVE=ON AMP_PARROT_ARCHIVE_DIR=$ARCH
PORT=$((PORT + 10))
STREAM_CALLERS_PORT_BASE=$PORT STREAM_CALLERS_WAIT_GREETING=1 STREAM_CALLERS_TALK_SEC=4 \
    STREAM_CALLERS_ALLOW_END=1 $CALLERS 127.0.0.1:4570/999999 50 500 0.2 > $LOG/callers.log 2>&1
grep -c "TTS request" $LOG/node.log | sed 's/^/  parrot speech requests: /'
$WAV $ARCH 1001 16000 1 4.0 500 || fail

echo "==== 5. A folder that can't be used: reported, and the parrot carries on"
stop_node
start_node $PARROT AMP_PARROT_ARCHIVE=ON AMP_PARROT_ARCHIVE_DIR=/proc/nope/archive
grep "Not archiving" $LOG/node.log | head -1
kill -0 $NODE_PID 2>/dev/null && echo "  ok   the parrot is running" || { echo "  FAIL it died"; fail; }
finish
