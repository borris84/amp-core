#!/bin/bash
# What the parrot says after a recording and when it starts: the order of the 
# speech and the caller's recording (a caller sends 4 s of a 500 Hz tone and 
# the audio that comes back is sorted into speech / the tone / quiet), the 
# wait before it speaks, custom phrases and blocks, no word "playback" unless asked
# for, editing the file while it runs, and a bad file.
. /e2e/common.sh
. /e2e/summary-common.sh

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
stop_node
rm -f $FILE
finish
