#!/bin/bash
# What the parrot says after a recording: sound files for the levels, and the greeting from the file
. /e2e/common.sh
. /e2e/summary-common.sh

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
rm -f $FILE
finish
