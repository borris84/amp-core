#!/bin/bash
# The parrot listen channel and the configurable session limit.
. /e2e/common.sh
export AMP_IAX_PORT=4570 AMP_HTTP_PORT=0 AMP_NET_TEST_BIND_ADDR4=0.0.0.0
run() {  # label, duck dB, VAR=value ...
    local label=$1 duck=$2; shift 2
    echo "---- $label"
    start_node $PARROT "$@"
    $LISTEN 127.0.0.1:4570/999999 $duck > $LOG/lt.log 2>&1
    local rc=$?
    sed -n '/^-----/,$p' $LOG/lt.log | grep -vE "^(call-test|parrot-listen-test) I:" | grep -E "^(L1|L2|A |B |PASS|FAIL)"
    grep -q "leaving the listen channel" $LOG/node.log && echo "L1 left the listen channel (0 again)"
    return $rc
}
run "limit 30 s, listen on, duck 20 dB" 20 AMP_PARROT_SESSION_LIMIT_SEC=30 AMP_PARROT_LISTEN=ON \
    AMP_PARROT_LISTEN_DUCK_DB=20 || fail
grep -q 'TTS request: "Back to the parrot."' $LOG/node.log && echo "said: Back to the parrot." || fail
run "duck 10 dB, nothing said going back" 10 AMP_PARROT_SESSION_LIMIT_SEC=30 AMP_PARROT_LISTEN=ON \
    AMP_PARROT_LISTEN_DUCK_DB=10 AMP_PARROT_LISTEN_EXIT_PROMPT= || fail
grep -q 'TTS request: "Back to the parrot."' $LOG/node.log && fail || echo "nothing said going back"
# These two are expected to fail the listen test: the point is what happens instead
echo "---- listen channel off: 0 does nothing, callers stay parrot callers"
run "listen off" 20 AMP_PARROT_SESSION_LIMIT_SEC=30 AMP_PARROT_LISTEN=OFF && { echo "UNEXPECTED: passed"; fail; }
grep -q "not enabled" $LOG/node.log && echo "0 ignored" || { echo "0 not reported as ignored"; fail; }
echo "---- AMP_PARROT_STREAM_GREETINGS=ON: new callers are heard while they are greeted"
run "greetings on" 20 AMP_PARROT_SESSION_LIMIT_SEC=30 AMP_PARROT_LISTEN=ON AMP_PARROT_STREAM_GREETINGS=ON \
    && { echo "UNEXPECTED: passed"; fail; }
grep -q "FAIL: L2 hears B during B's greeting" $LOG/lt.log && [ $(grep -c "^FAIL: " $LOG/lt.log) = 1 ] \
    && echo "B heard during its greeting (and nothing else changed)" || { echo "UNEXPECTED"; fail; }
echo "---- limit 0: no session limit"
run "no limit" 20 AMP_PARROT_SESSION_LIMIT_SEC=0 AMP_PARROT_LISTEN=ON && { echo "UNEXPECTED: passed"; fail; }
grep -q "session limit: none" $LOG/node.log && echo "no limit" || fail
grep -q "A ended -1 ms" $LOG/lt.log && echo "A was not ended" || { echo "A was ended"; fail; }
finish
