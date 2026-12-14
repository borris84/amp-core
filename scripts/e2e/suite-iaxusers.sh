#!/bin/bash
# Local IAX users (AMP_IAX_USERS): an IAX client logs in with its own name and
# secret and calls a node, without App Authentication; a shared login takes the
# callsign from the caller ID; a user's nodes; calltoken = no; registration; a
# second call of the same user replaces the first; the file is read again when
# it changes.
. /e2e/common.sh
CLIENT="python3 /e2e/iax-user-client.py"
U=/tmp/e2e/users.conf
mkdir -p /tmp/e2e
cat > $U <<'CONF'
; local IAX users for the test
[n2dyi]
secret = secret-one-2345
callsign = N2DYI

[iaxuser]
secret = shared-secret-678
callsigns = N2DYI, K6DLK

[limited]
secret = limited-secret-9
callsign = W1AW
nodes = 123456

[notoken]
secret = notoken-secret-0
callsign = KD2ABC
calltoken = no
CONF
chmod 640 $U

check() {  # want <client args...>
    local want=$1; shift
    local got
    got=$($CLIENT "$@" 2>&1 | tail -1)
    if [[ "$got" == $want* ]]; then echo "  ok   $* -> $got"; else echo "  FAIL $* -> $got (want $want)"; fail; fi
    sleep 0.3
}
logged() {  # pattern description
    grep -qE "$1" $LOG/node.log && echo "  ok   $2" || { echo "  FAIL $2: no \"$1\" in the log"; fail; }
}

# (OPEN: a node needs nothing, a local user still needs its secret)
start_node $HUB AMP_IAX_PORT=4569 AMP_HTTP_PORT=0 AMP_NET_TEST_BIND_ADDR4=0.0.0.0 AMP_IAX_AUTHMODE=OPEN \
    AMP_IAX_USERS=$U
echo "==== The file"
logged "Local IAX users: 4 from $U: iaxuser, limited, n2dyi, notoken" "4 users read"

echo "==== A user with its own callsign"
check "accept" call 4569 n2dyi secret-one-2345 999999
logged "is local user n2dyi, as N2DYI" "known as N2DYI"
check "reject" call 4569 n2dyi wrong-secret 999999

echo "==== A shared login: the callsign from the caller ID, only the listed ones"
check "accept" call 4569 iaxuser shared-secret-678 999999 --name "K6DLK Dave"
logged "is local user iaxuser, as K6DLK" "known as K6DLK"
check "accept" call 4569 iaxuser shared-secret-678 999999 --number n2dyi
logged "is local user iaxuser, as N2DYI" "the callsign from the calling number"
check "reject Not allowed" call 4569 iaxuser shared-secret-678 999999 --name W1AW
check "reject Not allowed" call 4569 iaxuser shared-secret-678 999999

echo "==== A user's nodes"
check "reject Wrong number" call 4569 limited limited-secret-9 999999

echo "==== calltoken = no"
check "accept" call 4569 notoken notoken-secret-0 999999 --no-token
check "calltoken asked" call 4569 n2dyi secret-one-2345 999999 --no-token

echo "==== Registration"
check "regack refresh=60" register 4569 n2dyi secret-one-2345
logged "Local user n2dyi registered from 127.0.0.1:[0-9]+ \(again every 60 s\)" "registered"
check "regack refresh=3600" register 4569 iaxuser shared-secret-678 --refresh 9999
check "regrej" register 4569 n2dyi wrong-secret
check "regrej" register 4569 nobody whatever
logged "Registration of n2dyi from 127.0.0.1:[0-9]+ refused" "a wrong secret is refused"
check "regack refresh=0" register 4569 n2dyi secret-one-2345 --release
logged "Local user n2dyi is no longer registered" "released"

echo "==== The same user again replaces its call"
$CLIENT call 4569 n2dyi secret-one-2345 999999 --hold 8 > $LOG/first.log 2>&1 &
FIRST=$!
sleep 2
check "accept" call 4569 n2dyi secret-one-2345 999999 --hold 1
wait $FIRST
grep -q "accept, hung up by the hub" $LOG/first.log && echo "  ok   the first call was hung up" \
    || { echo "  FAIL the first call: $(cat $LOG/first.log)"; grep -E "N2DYI|Hanging|local user" $LOG/node.log | tail -8; fail; }

echo "==== A node still calls in as before"
$CALL "iax:radio@127.0.0.1:4569/999999,none" answer > $LOG/ct.log 2>&1 && echo "  ok   radio" || { echo "  FAIL radio"; fail; }

echo "==== The file is read again when it changes"
printf '\n[k6dlk]\nsecret = added-later-1234\ncallsign = K6DLK\n' >> $U
sleep 3
check "accept" call 4569 k6dlk added-later-1234 999999
logged "Local IAX users: 5 from" "5 users now"
rm $U
sleep 3
# (with no users a registration isn't answered, as before)
check "timeout" register 4569 n2dyi secret-one-2345
logged "is gone, so there are none" "no file, no users"

finish
