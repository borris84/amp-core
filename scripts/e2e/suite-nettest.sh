#!/bin/bash
# The parrot's network test (Poker), what the greeting's status comes from: ASL's
# DNS (a stub here, its SRV answers bigger than 128 bytes), a poke that is tried
# three times, a DNS server that fails once, a node that doesn't answer, and one
# that isn't known. Then what a node reports to the stats server (its version), as
# the parrot asks for it with the network test, from a stand-in stats API.
. /e2e/common.sh
POKER=$W/bin/poker-test
echo -e "nameserver 127.0.0.1\noptions timeout:1 attempts:1" > /etc/resolv.conf
python3 /e2e/dns-stub.py > $LOG/dns.log 2>&1 &
DNS_PID=$!
python3 /e2e/pong-stub.py > $LOG/pong.log 2>&1 &
PONG_PID=$!
python3 /e2e/stats-api-stub.py > $LOG/stats-api.log 2>&1 &
API_PID=$!
sleep 1

# poke <node> <want code> <what>
poke() {
    $POKER $1 > $LOG/poke-$1.log 2>&1
    local line=$(grep "^code" $LOG/poke-$1.log)
    echo "  $1: $line"
    if [ "$(echo "$line" | awk '{print $2}')" = "$2" ]; then echo "  ok   $3"; else
        grep -v "^code" $LOG/poke-$1.log | sed 's/^/    /'; echo "  FAIL $3 (want code $2)"; fail; fi
}
echo "==== Network tests"
poke 1001 0 "reachable (a big SRV answer is read)"
poke 1002 0 "reachable: the third poke is answered"
grep -q "PONG to poke 3 (of 3 sent)" $LOG/poke-1002.log && echo "  ok   (the third poke)" || fail
poke 1003 -9 "a node that doesn't answer: unreachable, after three pokes"
grep -q "unreachable 1" $LOG/poke-1003.log && [ $(grep -c "No PONG to poke" $LOG/poke-1003.log) = 3 ] \
    && echo "  ok   (three pokes, isUnreachable)" || fail
poke 1004 0 "DNS fails once (SERVFAIL): asked again"
grep -q "trying again" $LOG/poke-1004.log && echo "  ok   (asked again)" || fail
poke 1005 -1 "a node that isn't known: the test couldn't be done"
grep -q "unreachable 0" $LOG/poke-1005.log && ! grep -q "trying again" $LOG/poke-1005.log \
    && echo "  ok   (not 'unreachable', and not asked again)" || fail

# version <node> <want version or -> <what>
version() {
    POKER_STATS_URL=http://127.0.0.1:8099/v1/stats/ $POKER $1 > $LOG/version-$1.log 2>&1
    local line=$(grep "^version" $LOG/version-$1.log)
    echo "  $1: $line"
    if [ "$(echo "$line" | awk '{print $2}')" = "$2" ]; then echo "  ok   $3"; else
        sed 's/^/    /' $LOG/version-$1.log; echo "  FAIL $3 (want version $2)"; fail; fi
}
echo "==== What the node runs (the stats API)"
version 1001 3.10.9 "ASL3, reporting"
version 1002 hamvoip-1.7.1-01/22/2022 "HamVoIP, reporting"
version 1003 - "stats two hours old: not reporting"
grep -q "why its stats are 120 min old" $LOG/version-1003.log && echo "  ok   (said why)" || fail
version 1004 - "no version in its stats"
version 1005 - "a web page instead of an answer"
version 1006 - "a node that the API doesn't know (404)"
grep -q "the stats API said 404" $LOG/version-1006.log && echo "  ok   (said why)" || fail
version 1007 - "a node that hasn't reported"
grep -q "no stats for the node" $LOG/version-1007.log && echo "  ok   (said why)" || fail
grep -q "GET /v1/stats/1001" $LOG/stats-api.log && echo "  ok   asked at the URL + the node" || fail
echo "---- dns"; sed 's/^/  /' $LOG/dns.log
kill $DNS_PID $PONG_PID $API_PID 2>/dev/null
finish
