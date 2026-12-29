#!/bin/bash
# What the parrot says after a recording: the levels, and short transmissions
. /e2e/common.sh
. /e2e/summary-common.sh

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
rm -f $FILE
finish
