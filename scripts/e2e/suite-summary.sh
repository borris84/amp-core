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
        $CALLERS 127.0.0.1:4570/999999 52 500 0.2 > $LOG/callers.log 2>&1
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
echo "---- a kerchunk (0.3 s): nothing to measure, so nothing is played back"
TALK_SEC=0.3 run
check S
saw "TTS request: \"Sorry, I didn't hear anything.\"" "said: Sorry, I didn't hear anything."
didnt "TTS request: \"Peak" "and nothing else"
stop_node
finish
