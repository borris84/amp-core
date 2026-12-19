#!/bin/bash
# What the hub says to one caller is heard instead of the conference, not over it: a
# bridging warning, and an app user's greeting (which the conference waits for). A 
# 3 kHz tone that another caller sends all the time stands in for the conference.
. /e2e/common.sh
export AMP_IAX_PORT=4570 AMP_HTTP_PORT=0 AMP_NET_TEST_BIND_ADDR4=0.0.0.0
CALLERS=$W/bin/stream-callers-test
export STREAM_CALLERS_RX_BUCKET_MS=100

echo "==== A bridging warning to call 1, while call 2 talks and call 3 listens"
start_node $HUB AMP_BRIDGE_CHECK=ON AMP_BRIDGE_GRACE_SEC=60 AMP_ASTDB_URL=OFF \
    AMP_BRIDGE_WARNING='Attention please. You are bridging other nodes to this one. Please disconnect them.'
STREAM_CALLERS_SCRIPT="0:1:talk=off,0:3:talk=off,4:1:links=T2001/T2002" \
    $CALLERS 127.0.0.1:4570/999999 20 500,3000,900 0.2 > $LOG/warn.log 2>&1
python3 /e2e/messages-check.py warning $LOG/warn.log || fail

echo "==== An app user's greeting, 3 s after it connects, while a node talks"
printf '[tester]\nsecret = tester-secret-123\ncallsign = N2DYI\n' > /tmp/e2e/msg-users.conf
chmod 640 /tmp/e2e/msg-users.conf
greeting() {  # name [VAR=value]
    local name=$1; shift
    start_node $HUB AMP_IAX_USERS=/tmp/e2e/msg-users.conf AMP_APP_GREETING_DELAY_MS=3000 "$@"
    $CALLERS 127.0.0.1:4570/999999 24 3000 0.2 > $LOG/talker.log 2>&1 &
    local CP=$!
    sleep 3
    STREAM_CALLERS_PORT_BASE=4640 STREAM_CALLERS_USER=tester STREAM_CALLERS_SECRET=tester-secret-123 \
        STREAM_CALLERS_SCRIPT="0:1:talk=off" $CALLERS 127.0.0.1:4570/999999 16 3000 0.2 > $LOG/app.log 2>&1
    wait $CP
    python3 /e2e/messages-check.py $name $LOG/app.log || fail
}
greeting greeting AMP_APP_GREETING_TEXT='Welcome to the test hub. There are several stations connected.'
echo "==== No greeting set: straight into the conference"
greeting none
finish
