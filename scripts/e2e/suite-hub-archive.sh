#!/bin/bash
# The hub's archive (AMP_ARCHIVE...): what is heard on a node as WAV files, at the
# highest rate of the callers heard (ulaw: 8 kHz, SLIN16: 16 kHz), mono or stereo
# (each caller in its place), turned on and off from the control socket, NEVER,
# and a node of its own that records the node it is linked to (like archivedir).
. /e2e/common.sh
export AMP_IAX_PORT=4570 AMP_HTTP_PORT=0 AMP_NET_TEST_BIND_ADDR4=0.0.0.0
SOCK=/tmp/e2e/harch.sock
DIR=/tmp/e2e/harch
RX="$W/bin/amp-rx -s $SOCK"
CALLERS=$W/bin/stream-callers-test
PORT=5000

# call <codec> <first node> <hz> <talk from> <talk to> <seconds>: one caller (in the background)
call() {
    PORT=$((PORT + 10))
    STREAM_CALLERS_PORT_BASE=$PORT STREAM_CALLERS_CODEC=$1 STREAM_CALLERS_FIRST=$2 \
        STREAM_CALLERS_SCRIPT="0:1:talk=off,$4:1:talk=on,$5:1:talk=off" STREAM_CALLERS_ALLOW_END=1 \
        $CALLERS 127.0.0.1:4570/999999 $6 $3 0.2 > $LOG/call-$PORT.log 2>&1 &
    CALLER_PIDS="$CALLER_PIDS $!"
}
# callers_done: waits for the callers (not the node, which runs in the background too)
callers_done() { wait $CALLER_PIDS; CALLER_PIDS=""; sleep 3; }
CALLER_PIDS=""
# files: what is in the folder (name, rate, channels, seconds, dB of each channel)
files() {
    python3 - ${1:-$DIR} <<'PY'
import os, sys, wave, struct, math
d = sys.argv[1]
for n in sorted(os.listdir(d)) if os.path.isdir(d) else []:
    if not n.endswith(".wav") or n.startswith("."):
        continue
    w = wave.open(os.path.join(d, n))
    ch, rate, frames = w.getnchannels(), w.getframerate(), w.getnframes()
    data = struct.unpack("<%dh" % (frames * ch), w.readframes(frames))
    db = []
    for c in range(ch):
        s = data[c::ch]
        ms = sum(x * x for x in s) / max(len(s), 1)
        db.append("%.0f" % (10 * math.log10(ms / 32767.0 ** 2 + 1e-12)))
    print(n, rate, ch, "%.1f" % (frames / rate), " ".join(db))
PY
}
count() { files "$@" | wc -l; }

rm -rf $DIR $SOCK
start_node $HUB AMP_CONTROL_SOCKET=$SOCK AMP_ARCHIVE=ON AMP_ARCHIVE_DIR=$DIR

echo "==== The command"
$RX "archive" | tee $LOG/out.log
grep -q "Archive: on" $LOG/out.log && echo "  ok   on (AMP_ARCHIVE=ON)" || fail

echo "==== A ulaw caller talks for 2 s: one file at 8 kHz"
call ulaw 1001 500 2 4 8; callers_done
files | tee $LOG/files.log
[ $(count) = 1 ] && grep -q -- "-1001.wav 8000 1 " $LOG/files.log && echo "  ok   one file, 8000 Hz mono" || fail
awk '{ exit !($4 >= 1.9 && $4 <= 3.0 && $5 > -25) }' $LOG/files.log && echo "  ok   about 2 s, the tone is in it" || fail

echo "==== A SLIN16 caller: 16 kHz"
rm -f $DIR/*.wav
call slin16 1002 700 2 4 8; callers_done
files | tee $LOG/files.log
[ $(count) = 1 ] && grep -q -- "-1002.wav 16000 1 " $LOG/files.log && echo "  ok   16000 Hz" || fail

echo "==== Both, one after the other without a pause: one file at the higher rate"
rm -f $DIR/*.wav
call ulaw 1001 500 2 4 10
call slin16 1002 700 4 6 10
callers_done
files | tee $LOG/files.log
[ $(count) = 1 ] && grep -q " 16000 1 " $LOG/files.log && echo "  ok   one file, 16000 Hz" || fail
awk '{ exit !($4 >= 3.8 && $4 <= 5.0) }' $LOG/files.log && echo "  ok   about 4 s" || fail

echo "==== Turned off from the socket: nothing is recorded; on again"
rm -f $DIR/*.wav
$RX "archive off"
call ulaw 1001 500 2 4 8; callers_done
[ $(count) = 0 ] && echo "  ok   no file while off" || { files; fail; }
$RX "archive on"
call ulaw 1001 500 2 4 8; callers_done
[ $(count) = 1 ] && echo "  ok   recording again" || fail
echo "---- the list"
$RX "archive list" | tee $LOG/out.log
grep -q "8000 Hz mono" $LOG/out.log && echo "  ok   listed" || fail
NAME=$(ls $DIR | grep -v "^\." | head -1)
$RX "archive delete $NAME"
[ $(count) = 0 ] && echo "  ok   deleted" || fail
stop_node

echo "==== STEREO: each caller in its place (1001 left, 1002 right)"
rm -rf $DIR
start_node $HUB AMP_CONTROL_SOCKET=$SOCK AMP_ARCHIVE=ON AMP_ARCHIVE_DIR=$DIR AMP_ARCHIVE_FORMAT=STEREO \
    AMP_STREAM_POSITIONS="1001:-100,1002:100"
call ulaw 1001 500 2 4 12
call slin16 1002 700 8 10 12
callers_done
files | tee $LOG/files.log
[ $(count) = 2 ] && echo "  ok   two files" || fail
grep -- "-1001.wav" $LOG/files.log | awk '{ exit !($3 == 2 && $5 > -25 && $6 < $5 - 30) }' \
    && echo "  ok   1001 on the left" || fail
grep -- "-1002.wav" $LOG/files.log | awk '{ exit !($2 == 16000 && $6 > -25 && $5 < $6 - 30) }' \
    && echo "  ok   1002 on the right, 16000 Hz" || fail
stop_node

echo "==== NEVER: can't be turned on"
rm -rf $DIR
start_node $HUB AMP_CONTROL_SOCKET=$SOCK AMP_ARCHIVE=NEVER AMP_ARCHIVE_DIR=$DIR
$RX "archive on" | tee $LOG/out.log
grep -q "never allowed" $LOG/out.log && echo "  ok   refused" || fail
call ulaw 1001 500 2 4 8; callers_done
[ $(count) = 0 ] && echo "  ok   nothing recorded" || fail
stop_node

echo "==== DTMF *77 on, *78 off: only for the nodes in AMP_DTMF_LINK_NODES"
# dcall <node> <keys>: presses the keys at 2 s, then talks from 5 to 7 s
dcall() {
    PORT=$((PORT + 10))
    STREAM_CALLERS_PORT_BASE=$PORT STREAM_CALLERS_CODEC=ulaw STREAM_CALLERS_FIRST=$1 \
        STREAM_CALLERS_SCRIPT="0:1:talk=off,2:1:dtmf=$2,5:1:talk=on,7:1:talk=off" STREAM_CALLERS_ALLOW_END=1 \
        $CALLERS 127.0.0.1:4570/999999 11 500 0.2 > $LOG/call-$PORT.log 2>&1
    sleep 3
}
rm -rf $DIR
start_node $HUB AMP_CONTROL_SOCKET=$SOCK AMP_ARCHIVE=OFF AMP_ARCHIVE_DIR=$DIR AMP_DTMF_LINK_NODES=1001
dcall 1002 '*77'
grep -q "DTMF \*77 from 1002 ignored (not in AMP_DTMF_LINK_NODES)" $LOG/node.log && [ $(count) = 0 ] \
    && echo "  ok   1002 (not in the list): not allowed, nothing recorded" || fail
dcall 1001 '*77'
grep -E "DTMF \*7[78] from" $LOG/node.log | cut -c1-150 | sed 's/^/  log: /'
grep -q "DTMF \*77 from 1001: Archive on." $LOG/node.log && [ $(count) = 1 ] \
    && echo "  ok   1001: on, and it recorded" || { files; fail; }
$RX "archive" | grep -q "Archive: on" && echo "  ok   (the socket says on too)" || fail
dcall 1001 '*78'
# (the caller's first half second, before it presses *78, can still be recorded:
# what it says after *78 isn't)
grep -q "DTMF \*78 from 1001: Archive off." $LOG/node.log && [ $(files | awk '$4 >= 1.5' | wc -l) = 1 ] \
    && echo "  ok   1001: off, and what it said after that isn't recorded" || { files; fail; }
dcall 1001 '*78'
grep -q "DTMF \*78 from 1001: Archive is already off." $LOG/node.log && echo "  ok   already off" || fail
stop_node
echo "---- no AMP_ARCHIVE: nothing happens"
rm -rf $DIR
start_node $HUB AMP_CONTROL_SOCKET=$SOCK AMP_ARCHIVE_DIR=$DIR AMP_DTMF_LINK_NODES=1001
dcall 1001 '*77'
grep -q "DTMF \*77 from 1001 ignored (no AMP_ARCHIVE=ON or OFF for this node)" $LOG/node.log && [ $(count) = 0 ] \
    && echo "  ok   ignored, nothing recorded" || { files; fail; }
stop_node
echo "---- no AMP_DTMF_LINK_NODES: nothing happens"
start_node $HUB AMP_CONTROL_SOCKET=$SOCK AMP_ARCHIVE=OFF AMP_ARCHIVE_DIR=$DIR
dcall 1001 '*77'
grep -q "DTMF \*77 from 1001 ignored (no AMP_DTMF_LINK_NODES)" $LOG/node.log && [ $(count) = 0 ] \
    && echo "  ok   ignored, nothing recorded" || { files; fail; }
stop_node

echo "==== A node of its own (999998, AMP_NODE1_ARCHIVE=ON) linked to 999999 records it"
rm -rf $DIR /tmp/e2e/harch-links.json
start_node $HUB AMP_CONTROL_SOCKET=$SOCK AMP_NODE1_NUMBER=999998 AMP_NODE1_ARCHIVE=ON \
    AMP_NODE1_ARCHIVE_DIR=$DIR AMP_LINKS_FILE=/tmp/e2e/harch-links.json
$RX "rpt cmd 999998 ilink 3 999999" | head -3
sleep 2
grep -E "Link:|Archive" $LOG/node.log | tail -4 | cut -c1-150 | sed 's/^/  log: /'
call ulaw 1001 500 2 4 8; callers_done
files | tee $LOG/files.log
[ $(count) -ge 1 ] && awk '{ exit !($5 > -30) }' $LOG/files.log && echo "  ok   999998 recorded what 999999 heard" || fail
finish
