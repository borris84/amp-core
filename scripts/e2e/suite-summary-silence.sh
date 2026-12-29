#!/bin/bash
# What the parrot says after a recording: a caller that hangs up, and transmissions with no sound
. /e2e/common.sh
. /e2e/summary-common.sh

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
