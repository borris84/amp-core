#!/bin/bash
# Text messages are acknowledged. A SharkRF M1KE sends its link list again until it is,
# and after 5 s gives up on the call and makes a new one (see m1ke-client.py). Also a 
# node that calls again without having hung up, and the reason of a hangup in the log.
. /e2e/common.sh
check() {  # what got want
    [ "$2" = "$3" ] && echo "  ok   $1: $2" || { echo "  FAIL $1: $2 (want $3)"; fail; }
}
# (the hub and the parrot at the same time, each with its own log and failures)
one() {  # name binary port
    local prog=$1 port=$3 log=$LOG/$1.log
    env AMP_IAX_PORT=$port AMP_CONTROL_SOCKET=/tmp/e2e/$prog.sock AMP_HTTP_PORT=0 AMP_NET_TEST_BIND_ADDR4=0.0.0.0 \
        $2 > $log 2>&1 &
    local pid=$!
    sleep 3
    check "$prog, a call of 35 s" "$(python3 /e2e/m1ke-client.py $port 999999 keep 35 2>&1 | tail -1)" \
        "calls=1 resent=0 lists=4 acks=4"
    sleep 1
    check "$prog, calling again" "$(python3 /e2e/m1ke-client.py $port 999999 again 2>&1 | tail -1)" \
        "resend=yes other=kept same=ended"
    grep -q "Node 1999 called 999999 again" $log && echo "  ok   $prog: and it's in the log" || { echo "  FAIL $prog: not in the log"; fail; }
    grep -qF "got HANGUP (Bye?now, code 16)" $log && echo "  ok   $prog: the reason of the hangup" || 
        { echo "  FAIL $prog: the reason of the hangup"; grep "got HANGUP" $log; fail; }
    kill -0 $pid 2>/dev/null || { echo "  FAIL $prog isn't running any more"; tail -30 $log; fail; }
    kill $pid 2>/dev/null
    return $FAILS
}
one hub $HUB 4569 & H=$!
one parrot $PARROT 4570 & P=$!
wait $H || FAILS=$((FAILS + 1))
wait $P || FAILS=$((FAILS + 1))
finish
