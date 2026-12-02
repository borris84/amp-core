#!/bin/bash
# The parrot saying when a recording has a PL tone (CTCSS) or a DCS code under 
# the audio: a caller sends 6 seconds of audio with the tone under it, once the 
# parrot's greeting is over, and the parrot's analysis of the recording is 
# checked in its log (what it found, and what it said).
. /e2e/common.sh
export AMP_IAX_PORT=4570 AMP_HTTP_PORT=0 AMP_NET_TEST_BIND_ADDR4=0.0.0.0
export AMP_PARROT_SESSION_LIMIT_SEC=0
CALLERS=$W/bin/stream-callers-test
PORT=4700

# run <label> <env...>: one caller with the given sub-audible signal. Waits for the 
# greeting, talks for 6 s and waits for the parrot to analyze it.
run() {
    local label=$1; shift
    PORT=$((PORT + 10))
    echo "---- $label"
    : > $LOG/node.log.mark
    local before=$(wc -l < $LOG/node.log)
    env "$@" STREAM_CALLERS_PORT_BASE=$PORT STREAM_CALLERS_WAIT_GREETING=1 STREAM_CALLERS_TALK_SEC=6 \
        STREAM_CALLERS_ALLOW_END=1 $CALLERS 127.0.0.1:4570/999999 34 500 0.2 > $LOG/callers.log 2>&1
    tail -n +$((before + 1)) $LOG/node.log > $LOG/new.log
}
saw() {  # pattern, description
    if grep -q "$1" $LOG/new.log; then echo "  ok   $2"; else echo "  FAIL $2 (no '$1')"; fail; fi
}
didnt() {
    if grep -q "$1" $LOG/new.log; then echo "  FAIL $2 ('$1' is in the log)"; grep "$1" $LOG/new.log | head -2; fail; else echo "  ok   $2"; fi
}
showlog() { grep -E "PL tone|DCS code|Record end|TTS request: \"Peak" $LOG/new.log | cut -c1-200; }

start_node $PARROT

run "no tone"
showlog
saw "Record end" "the recording was made and analyzed"
didnt "PL tone" "no PL tone reported"
didnt "DCS code" "no DCS code reported"

run "PL tone 100.0 Hz at -25 dB" STREAM_CALLERS_PL=100.0
showlog
saw "PL tone 100.0 Hz" "the PL tone is logged at 100.0 Hz"
saw "PL tone detected, 100 point 0 hertz" "and said"

run "PL tone 141.3 Hz at -15 dB" STREAM_CALLERS_PL=141.3 STREAM_CALLERS_SUB_DB=-15
showlog
saw "PL tone 141.3 Hz" "the PL tone is logged at 141.3 Hz"
saw "PL tone detected, 141 point 3 hertz" "and said"

run "DCS 023" STREAM_CALLERS_DCS=023
showlog
saw "DCS code 023 " "DCS code 023 is logged"
saw "DCS code detected, 0 2 3" "and said, a digit at a time"
didnt "PL tone" "and no PL tone"

run "DCS 023 inverted (the same air signal as 047)" STREAM_CALLERS_DCS=023i
showlog
saw "DCS code 047 " "read as 047"

stop_node
echo "---- AMP_PARROT_TONE_DETECT=OFF"
start_node $PARROT AMP_PARROT_TONE_DETECT=OFF
run "PL tone with detection off" STREAM_CALLERS_PL=100.0
showlog
saw "Record end" "the recording was made and analyzed"
didnt "PL tone" "nothing reported"
grep -q "detection is off" $LOG/node.log && echo "  ok   logged at start" || { echo "  FAIL not logged"; fail; }
finish
