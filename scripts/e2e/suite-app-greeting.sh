#!/bin/bash
# The sound file played to app callers after a delay (amp-hub).
. /e2e/common.sh
start_appauth_stub
$CALL --write-tone-wav $LOG/greet.wav 1.5
APP="iax:allstar-public@127.0.0.1:4569/999999,allstar"
APPENV="AMP_IAX_PORT=4569 AMP_IAX_APPAUTH=ON AMP_APPAUTH_URL=http://127.0.0.1:8099/validate"
check() {  # delayMs
    $CALL "$APP" app-greeting $1 1500 > $LOG/ct.log 2>&1 || fail
    sed -n '/^-----/,$p' $LOG/ct.log | grep -E "^(Greeting|PASS|FAIL)"
    sleep 1
}
echo "---- default delay (3000 ms)"
start_node $HUB $APPENV AMP_APP_GREETING_FILE=$LOG/greet.wav
check 3000
echo "---- AMP_APP_GREETING_DELAY_MS=1000"
start_node $HUB $APPENV AMP_APP_GREETING_FILE=$LOG/greet.wav AMP_APP_GREETING_DELAY_MS=1000
check 1000
echo "---- a node call gets no greeting and normal audio"
$CALL "iax:radio@127.0.0.1:4569/999999,none" ulaw 0 4 > $LOG/ct.log 2>&1 || fail
grep -E "^(PASS|FAIL)" $LOG/ct.log
echo "---- missing file is reported, the hub still runs"
start_node $HUB $APPENV AMP_APP_GREETING_FILE=$LOG/nope.wav
grep -q "Unable to load app greeting" $LOG/node.log && echo "reported" || { echo "NOT reported"; fail; }
finish
