#!/bin/bash
# What the parrot says after a recording and when it starts: the order of the 
# speech and the caller's recording (a caller sends 4 s of a 500 Hz tone and 
# the audio that comes back is sorted into speech / the tone / quiet), the 
# wait before it speaks, custom phrases and blocks, no word "playback" unless asked
# for, editing the file while it runs, and a bad file.
. /e2e/common.sh
export AMP_IAX_PORT=4570 AMP_HTTP_PORT=0 AMP_NET_TEST_BIND_ADDR4=0.0.0.0
export AMP_PARROT_SESSION_LIMIT_SEC=0 AMP_PARROT_LEVEL_THRESHOLDS="-3,-8,-22,-30"
CALLERS=$W/bin/stream-callers-test
FILE=/tmp/e2e/summary.json
TL="python3 /e2e/timeline.py"
PORT=4800
mkdir -p /tmp/e2e
rm -f $FILE

# run: one caller that talks for 4 s once the greeting is over; the log from the 
# parrot after that is in new.log and what came back is in callers.log
run() {
    PORT=$((PORT + 10))
    local before=$(wc -l < $LOG/node.log)
    STREAM_CALLERS_PORT_BASE=$PORT STREAM_CALLERS_WAIT_GREETING=1 STREAM_CALLERS_TALK_SEC=${TALK_SEC:-4} \
        STREAM_CALLERS_RX_TIMELINE=1 STREAM_CALLERS_ALLOW_END=1 \
        $CALLERS 127.0.0.1:4570/999999 52 500 ${AMPL:-0.2} > $LOG/callers.log 2>&1
    tail -n +$((before + 1)) $LOG/node.log > $LOG/new.log
    grep -E "TTS request: \"(Peak|Level|Your|Here|Okay|Hey|Oof|Whoa|Yeah|Sorry)" $LOG/new.log | cut -c1-170
}
check() {  # args for timeline.py; sets LEAD
    local out; out=$($TL $LOG/callers.log "$@"); local rc=$?
    echo "$out" | grep -v "^LEAD"
    LEAD=$(echo "$out" | sed -n 's/^LEAD //p')
    [ $rc -eq 0 ] || fail
}
saw() {
    if grep -q "$1" $LOG/new.log; then echo "  ok   $2"; else echo "  FAIL $2 (no '$1')"; fail; fi
}
didnt() {
    if grep -q "$1" $LOG/new.log; then echo "  FAIL $2 ('$1' is in the log)"; fail; else echo "  ok   $2"; fi
}

echo "==== 1. The built-in wording: speech, a pause, then the recording. No 'playback'."
start_node $PARROT
run
check ST
LEAD0=$LEAD
saw "TTS request: \"Peak is minus .*db, Average is minus .*db. Level is good.\"" "the usual wording"
didnt "TTS request: .*layback" "and no 'playback' said"
saw "TTS request: \"Parrot connected. Stand by.\"" "the usual greeting"
saw "TTS request: \".*CODEC is 16K linear. Ready to record.\"" "and the rest of it"
stop_node

echo "==== 2. The wait before it speaks: 1500 ms instead of 500"
start_node $PARROT AMP_PARROT_SPEAK_DELAY_MS=1500 AMP_PARROT_SUMMARY_FILE=$FILE
run
check ST
echo "  lead $LEAD ms, was $LEAD0 ms with 500"
D=$((LEAD - LEAD0))
if [ $D -ge 800 ] && [ $D -le 1200 ]; then echo "  ok   1000 ms longer ($D)"; else echo "  FAIL not 1000 ms longer ($D)"; fail; fi

echo "==== 3. The file is made after the parrot started: the recording first, then the speech"
cat > $FILE <<JSON
{ "summary": "{audio}{pause:700}{level} {measurements}" }
JSON
run
check TS
saw "Parrot summary loaded again" "the file was found and loaded"

echo "==== 4. Phrases and blocks of your own, in another order (edited while it runs)"
sleep 1.2
cat > $FILE <<JSON
{
  "blocks": {
    "hello": ["Here goes."],
    "level.good": ["Your audio level is just right.", "Yeah, that's a good level."],
    "playback": ["Playback."]
  },
  "summary": "{hello} {level} {audio} {measurements}"
}
JSON
run
check STS
saw "TTS request: \"Here goes. Your audio level is just right\\|TTS request: \"Here goes. Yeah, that's a good level" "the phrases are used"
saw "TTS request: \"Peak is minus" "the measurements come after the recording"
didnt "TTS request: .*layback" "and no 'playback' said (the block isn't in the summary)"

echo "==== 5. A block that is in the summary is said"
sleep 1.2
cat > $FILE <<JSON
{ "blocks": { "playback": "Playback." }, "summary": "{measurements} {playback} {audio}" }
JSON
run
check ST
saw "TTS request: .*Playback" "the 'playback' block is said when the summary has it"

echo "==== 6. A file with a mistake in it: reported, and the last good one stays in use"
sleep 1.2
echo '{ "summary": "{peek}" }' > $FILE
run
check ST
saw "Parrot summary not changed" "the mistake is reported"
saw "TTS request: \"Peak is minus" "and the one before is still used"
rm -f $FILE

echo "==== 7. The level from the peak or the average (peak about -14, average about -17)"
start_node $PARROT AMP_PARROT_LEVEL_THRESHOLDS="-3,-8,-16,-30" AMP_PARROT_LEVEL_MEASURE=DBFS_PEAK
run
saw "TTS request: \".*Level is good" "DBFS_PEAK: good (the peak is above -16)"
stop_node
start_node $PARROT AMP_PARROT_LEVEL_THRESHOLDS="-3,-8,-16,-30" AMP_PARROT_LEVEL_MEASURE=DBFS_AVERAGE
run
grep -q "Parrot level from the average" $LOG/node.log && echo "  ok   DBFS_AVERAGE is used" || { echo "  FAIL DBFS_AVERAGE not used"; fail; }
saw "TTS request: \".*Level is low" "DBFS_AVERAGE: low (the average is below -16)"
stop_node

echo "==== 8. The seven levels on the average (the defaults: -16,-19,-22,-30,-39,-59)"
start_node $PARROT AMP_PARROT_LEVEL_THRESHOLDS= AMP_PARROT_LEVEL_MEASURE=DBFS_AVERAGE
run
grep -q "thresholds \[-16,-19,-22,-30,-39,-59\]" $LOG/node.log && echo "  ok   the default thresholds" || { echo "  FAIL"; grep "Parrot level" $LOG/node.log; fail; }
saw "TTS request: \".*Average is minus 17db. Level is critically high" "average -17: critically high"
echo "---- a kerchunk (0.3 s): no reply at all"
TALK_SEC=0.3 run
saw "Record ignored (a .* ms transmission, under 1000 ms)" "ignored"
didnt "TTS request: \"\(Sorry\|Peak\)" "nothing said"
didnt "Playback start\|Level 0 sound" "nothing played"
echo "---- 1.2 s (under a whole second is measured): judged on what there is"
TALK_SEC=1.2 run
saw "TTS request: \".*Average is minus 1[0-9]db. Level is" "the level is said (not 'nothing heard')"
didnt "TTS request: \"Sorry" "and not 'Sorry, I didn't hear anything'"
stop_node
echo "---- AMP_PARROT_MIN_RECORD_MS=0: 0.3 s is replied to, too short to measure: nothing heard"
start_node $PARROT AMP_PARROT_LEVEL_THRESHOLDS= AMP_PARROT_LEVEL_MEASURE=DBFS_AVERAGE AMP_PARROT_MIN_RECORD_MS=0
TALK_SEC=0.3 run
check S
saw "TTS request: \"Sorry, I didn't hear anything.\"" "said: Sorry, I didn't hear anything."
didnt "TTS request: \"Peak" "and nothing else"
stop_node

echo "==== 9. Sound files for the levels: the sound, the recording right after it, then the numbers"
LV=/tmp/e2e/levels
rm -rf $LV
# Two files for each level (a tone at 1200 + 100 x level Hz, 1 s and 1.5 s), and
# something that isn't one
python3 -c "
import math, struct, os
for n in range(7):
    os.makedirs('$LV/%d' % n, exist_ok=True)
    hz = 1200 + 100 * n
    for name, sec in (('a', 1.0), ('b', 1.5)):
        with open('$LV/%d/%s.s48' % (n, name), 'wb') as f:
            f.write(b''.join(struct.pack('<h', int(8000 * math.sin(2 * math.pi * hz * i / 48000))) for i in range(int(48000 * sec))))
open('$LV/3/notes.txt', 'w').write('not a sound')
"
echo '{ "summary": "{level_audio} {audio} {measurements} {tone}" }' > $FILE
start_node $PARROT AMP_PARROT_SUMMARY_FILE=$FILE AMP_PARROT_LEVEL_AUDIO_DIR=$LV \
    AMP_PARROT_LEVEL_THRESHOLDS= AMP_PARROT_LEVEL_MEASURE=DBFS_AVERAGE AMP_PARROT_MIN_RECORD_MS=0
grep -q "Level 3 sounds: 2 file(s)" $LOG/node.log && echo "  ok   2 files for each level (notes.txt isn't one)" || { echo "  FAIL"; grep "Level . sounds" $LOG/node.log; fail; }
gaps() {  # the longest quiet between the first sound and the end (ms)
    grep "^TIMELINE:" $LOG/callers.log | tail -1 | python3 -c "
import sys
runs = [(r.split(':')[0], int(r.split(':')[1])) for r in sys.stdin.read().split()[1:]]
while runs and runs[0][0] in 'G_': runs.pop(0)
while runs and runs[-1][0] == '_': runs.pop()
print(max([ms for k, ms in runs if k == '_'] or [0]))"
}
run
check STS
saw "Level 5 sound: $LV/5/" "the critically high sound (average -17)"
saw "TTS request: \"Peak is minus 14db, Average is minus 17db.\"" "and then the numbers"
G=$(gaps); echo "  longest quiet after the start: $G ms"
[ "$G" -lt 300 ] && echo "  ok   no gaps (the speech was made while the sound and the recording played)" || fail
echo "---- the second time, the other file"
F1=$(grep -o "Level 5 sound: [^ ]*" $LOG/new.log)
run
F2=$(grep -o "Level 5 sound: [^ ]*" $LOG/new.log)
[ -n "$F1" ] && [ -n "$F2" ] && [ "$F1" != "$F2" ] && echo "  ok   $F1, then $F2" || { echo "  FAIL '$F1' '$F2'"; fail; }
echo "---- 0.3 s (AMP_PARROT_MIN_RECORD_MS=0): the level 0 sound instead of the words, and no playback"
TALK_SEC=0.3 run
check S
saw "Level 0 sound: $LV/0/" "the level 0 sound"
didnt "TTS request: \"Sorry" "and not the words"
stop_node

echo "==== 10. The greeting from the file: phrases picked at random, in another order"
rm -f $FILE
cat > $FILE <<JSON
{
  "blocks": {
    "greeting.connected": ["Hi there. Hang on.", "Hello. One moment."],
    "greeting": "{greeting.ready} {greeting.codec}",
    "greeting.ready": ["Go ahead.", "Ready when you are."],
    "greeting.codec": "You are on {codec}."
  }
}
JSON
start_node $PARROT AMP_PARROT_SUMMARY_FILE=$FILE
run
saw "TTS request: \"\(Hi there. Hang on.\|Hello. One moment.\)\"" "the first part"
saw "TTS request: \"\(Go ahead.\|Ready when you are.\) You are on 16K linear.\"" "the second part, in its order"
didnt "TTS request: \"Parrot connected" "and not the built-in wording"
echo "---- nothing to say first: straight on to the rest"
sleep 1.2
sed -i 's/\["Hi there. Hang on.", "Hello. One moment."\]/""/' $FILE
run
didnt "TTS request: \"\(Hi there\|Hello. One\)" "the first part isn't said"
saw "TTS request: \"\(Go ahead.\|Ready when you are.\) You are on 16K linear.\"" "the second part is"
check ST
stop_node

echo "==== 11. A caller that hangs up while the parrot is talking: the rest isn't made"
# Six long pieces of speech, made one after the other; the caller hangs up 1.1 s
# after it stops talking, as they start to be made
rm -f $FILE
cat > $FILE <<'JSON'
{ "summary": "{long}{pause:100}{long}{pause:100}{long}{pause:100}{long}{pause:100}{long}{pause:100}{long} {audio}",
  "blocks": { "long": "This is a long sentence for the test, so that each piece of speech takes a while to make, and some of it is still waiting when the caller hangs up. {measurements}" } }
JSON
start_node $PARROT AMP_PARROT_SUMMARY_FILE=$FILE
before=$(wc -l < $LOG/node.log)
STREAM_CALLERS_PORT_BASE=4990 STREAM_CALLERS_SCRIPT="0:1:talk=off,14:1:talk=on,17:1:talk=off,18.1:1:hangup" \
    STREAM_CALLERS_ALLOW_END=1 $CALLERS 127.0.0.1:4570/999999 21 500 0.2 > $LOG/callers.log 2>&1
sleep 5
tail -n +$((before + 1)) $LOG/node.log > $LOG/new.log
grep -E "Record (start|end)|Call ended|TTS request" $LOG/new.log | cut -c1-140 | sed 's/^/  log: /'
saw "Call ended" "the call ended"
saw "TTS request dropped (the call has ended)" "what was still to be said wasn't made"
stop_node

echo "==== 12. A transmission with no sound in it is still one: 'nothing heard'"
rm -f $FILE
start_node $PARROT AMP_PARROT_LEVEL_THRESHOLDS= AMP_PARROT_LEVEL_MEASURE=DBFS_AVERAGE
echo "---- 3 s of digital silence (the frames are sent, every sample is 0)"
TALK_SEC=3 AMPL=0 run
saw "Record end (the audio stopped, [23][0-9][0-9][0-9] ms)" "the whole transmission is recorded"
saw "TTS request: \"Sorry, I didn't hear anything.\"" "said: Sorry, I didn't hear anything."
echo "---- 3 s of a tone at -63 dBFS (too quiet to count as sound)"
TALK_SEC=3 AMPL=0.001 run
saw "Record end (the audio stopped, [23][0-9][0-9][0-9] ms)" "recorded"
saw "TTS request: \"Sorry, I didn't hear anything.\"" "said: Sorry, I didn't hear anything."
echo "---- 3 s of a tone at -50 dBFS: level 1 (very low), too quiet for the playback to find
---- where the sound starts: all of it is played"
TALK_SEC=3 AMPL=0.0045 run
saw "TTS request: \".*Level is very low" "level 1 (very low)"
saw "Recording to play: [23][0-9][0-9][0-9] ms (all of it, level 1)" "all of it is played"
echo "---- 3 s at -17 dBFS: from where the sound starts, as before"
TALK_SEC=3 AMPL=0.2 run
saw "Recording to play: [0-9]* ms\$" "trimmed as usual (not level 1)"
echo "---- a station that sends silence all the time (like the Telephone Portal): nothing"
before=$(wc -l < $LOG/node.log)
STREAM_CALLERS_PORT_BASE=4995 STREAM_CALLERS_ALLOW_END=1 $CALLERS 127.0.0.1:4570/999999 30 500 0 > $LOG/callers.log 2>&1
tail -n +$((before + 1)) $LOG/node.log > $LOG/new.log
didnt "Record start" "no recording"
didnt "TTS request: \"Sorry" "and nothing said"
stop_node
rm -f $FILE
finish
