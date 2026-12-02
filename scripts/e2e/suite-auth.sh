#!/bin/bash
# Who is let in, on the hub and the parrot, with app authentication on and off.
. /e2e/common.sh
start_appauth_stub
expect() {  # pass|reject <call-test args>
    local want=$1; shift
    $CALL "$@" > $LOG/ct.log 2>&1
    local rc=$? got=reject
    [ $rc -eq 0 ] && got=pass
    grep -q "calls did not come up" $LOG/ct.log || [ $rc -eq 0 ] || got="fail(rc=$rc)"
    printf "%-9s expected %-6s got %-8s %s\n" "$([ $got = $want ] && echo OK || echo MISMATCH)" $want $got "$*"
    [ $got = $want ] || fail
    sleep 1
}
APPENV="AMP_IAX_APPAUTH=ON AMP_APPAUTH_URL=http://127.0.0.1:8099/validate"
for prog in hub parrot; do
    if [ $prog = hub ]; then BIN=$HUB; PORT=4569; else BIN=$PARROT; PORT=4570; fi
    APP="iax:allstar-public@127.0.0.1:$PORT/999999,allstar"
    NODE="iax:radio@127.0.0.1:$PORT/999999,none"
    echo "===== $prog, AMP_IAX_AUTHMODE=OPEN, app auth ON"
    start_node $BIN AMP_IAX_PORT=$PORT AMP_HTTP_PORT=0 AMP_NET_TEST_BIND_ADDR4=0.0.0.0 $APPENV
    expect pass   "$NODE" answer
    expect pass   "$APP" answer
    CALL_TEST_APP_NAME=badtok/N0CALL expect reject "$APP" answer
    echo "===== $prog, AMP_IAX_AUTHMODE=OPEN, app auth OFF"
    start_node $BIN AMP_IAX_PORT=$PORT AMP_HTTP_PORT=0 AMP_NET_TEST_BIND_ADDR4=0.0.0.0
    expect pass   "$NODE" answer
    expect reject "$APP" answer
done
finish
