# Shared by the summary suites: what the parrot says after a recording. (They are four, to 
# run at the same time.)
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

