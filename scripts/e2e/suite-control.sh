#!/bin/bash
# The local command socket that scripts use instead of "asterisk -rx":
# "rpt show variables <node>" and "rpt stats <node>" against a running parrot
# and hub, while callers are talking and after.
. /e2e/common.sh
export AMP_IAX_PORT=4570 AMP_HTTP_PORT=0 AMP_NET_TEST_BIND_ADDR4=0.0.0.0
CALLERS=$W/bin/stream-callers-test
RX="$W/bin/amp-rx -s /tmp/e2e/node.sock"
SOCK=/tmp/e2e/node.sock
mkdir -p /tmp/e2e

var() { $RX "rpt show variables 999999" | sed -n "s/^   $1=//p"; }
expect() {  # label, have, want
    if [ "$2" = "$3" ]; then echo "  ok   $1 = '$2'"; else echo "  FAIL $1 = '$2' (want '$3')"; fail; fi
}

for who in parrot hub; do
    [ $who = parrot ] && BIN=$PARROT || BIN=$HUB
    echo "==== $who"
    rm -f $SOCK
    start_node $BIN AMP_CONTROL_SOCKET=$SOCK AMP_PARROT_SESSION_LIMIT_SEC=0
    [ $who = hub ] && sleep 1
    echo "---- idle"
    $RX "rpt show variables 999999"
    expect RPT_RXKEYED "$(var RPT_RXKEYED)" 0
    expect RPT_TXKEYED "$(var RPT_TXKEYED)" 0
    expect RPT_NUMLINKS "$(var RPT_NUMLINKS)" 0
    expect RPT_LINKS "$(var RPT_LINKS)" 0
    expect RPT_ALINKS "$(var RPT_ALINKS)" ""
    echo "---- two callers talk together (10 s), we look while they do"
    STREAM_CALLERS_TALK_SEC=10 STREAM_CALLERS_DTMF=2 $CALLERS 127.0.0.1:4570/999999 18 500,700 0.2 > $LOG/callers.log 2>&1 &
    CP=$!
    # They are all up after about 3 s, and talk from 2 s after that
    for i in $(seq 1 60); do
        [ "$(var RPT_NUMLINKS)" = "2" ] && [ "$(var RPT_RXKEYED)" = "1" ] && break
        sleep 0.5
    done
    $RX "rpt show variables 999999"
    expect RPT_NUMLINKS "$(var RPT_NUMLINKS)" 2
    expect RPT_NUMALINKS "$(var RPT_NUMALINKS)" 2
    expect RPT_RXKEYED "$(var RPT_RXKEYED)" 1
    expect RPT_LINKS "$(var RPT_LINKS)" "2,T1001,T1002"
    expect RPT_ALINKS "$(var RPT_ALINKS)" "2,1001TK,1002TK"
    # What we are sending: the parrot's greeting / the hub's mix for each caller
    [ $who = hub ] && expect RPT_TXKEYED "$(var RPT_TXKEYED)" 1
    echo "---- rpt stats while they talk"
    $RX "rpt stats 999999" | grep -E "Signal on input|Keyups|Parrot Mode|Nodes currently|Last DTMF"
    wait $CP
    sleep 2
    echo "---- after: nobody is talking, they are still connected"
    expect RPT_RXKEYED "$(var RPT_RXKEYED)" 0
    expect RPT_NUMLINKS "$(var RPT_NUMLINKS)" 2
    expect RPT_ALINKS "$(var RPT_ALINKS)" "2,1001TU,1002TU"
    S=$($RX "rpt stats 999999")
    echo "$S" | grep -E "Keyups|TX time|Kerchunks|Last DTMF"
    echo "$S" | grep -q "Keyups since system initialization\.*: 2$" && echo "  ok   2 keyups" || { echo "  FAIL keyups"; fail; }
    echo "$S" | grep -qE "TX time since system initialization\.*: 00:00:(19|20|21):[0-9]+$" && echo "  ok   TX time about 20 s" || { echo "  FAIL TX time"; fail; }
    [ $who = parrot ] && { echo "$S" | grep -q "Parrot Mode\.*: ENABLED" && echo "  ok   parrot mode" || { echo "  FAIL parrot mode"; fail; }; }
    echo "---- mistakes"
    expect "wrong node" "$($RX rpt show variables 12345)" "Unknown node number 12345."
    expect "unknown command" "$($RX nonsense | head -1)" "No such command 'nonsense' (type 'help' for the commands available)."
    echo "$($RX rpt show variables)" | head -1
    stop_node
    echo "---- the socket goes away with the program"
    [ ! -e $SOCK ] && echo "  ok   socket removed" || { echo "  FAIL socket still there"; fail; }
    $RX "rpt stats 999999" 2>&1 | head -1
done

echo "==== socket permissions and options"
rm -f $SOCK
start_node $PARROT AMP_CONTROL_SOCKET=$SOCK AMP_CONTROL_SOCKET_MODE=666
expect "mode 666" "$(stat -c %a $SOCK)" 666
stop_node
start_node $PARROT AMP_CONTROL_SOCKET=$SOCK
expect "default mode" "$(stat -c %a $SOCK)" 660
stop_node
start_node $PARROT AMP_CONTROL_SOCKET=OFF
[ ! -e $SOCK ] && echo "  ok   OFF: no socket" || { echo "  FAIL socket with OFF"; fail; }
grep -q "Control socket is off" $LOG/node.log && echo "  ok   logged" || fail
stop_node
start_node $PARROT AMP_CONTROL_SOCKET=/nonexistent/dir/x.sock
kill -0 $NODE_PID 2>/dev/null && echo "  ok   a bad path doesn't stop the node" || { echo "  FAIL node died"; fail; }
grep "No control socket" $LOG/node.log | head -1
finish
