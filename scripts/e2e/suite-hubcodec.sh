#!/bin/bash
# The CODEC of a link between nodes: two hubs (4570 and 4571), each with a node.
#   - two hubs with the defaults: 48K linear
#   - to a hub without 48K linear (as ASL3 or an Ampersand server): the next CODEC both have
#   - AMP_CODEC_PRIORITY decides what the calling hub asks for
. /e2e/common.sh
export AMP_HTTP_PORT=0 AMP_NET_TEST_BIND_ADDR4=0.0.0.0
SOCK=/tmp/e2e/hubcodec.sock
RX="$W/bin/amp-rx -s $SOCK"
mkdir -p /tmp/e2e
B_PID=""

# Hub B: node 999998 on 4571, with what is given
start_b() {
    [ -n "$B_PID" ] && kill $B_PID 2>/dev/null; sleep 1
    env AMP_IAX_PORT=4571 AMP_NODE0_NUMBER=999998 AMP_CONTROL_SOCKET=OFF "$@" $HUB > $LOG/b.log 2>&1 &
    B_PID=$!
}
# Hub A (node 999999 on 4570, with what is given) links to B; the CODEC B assigns
link() {  # want-mask description [A's env ...]
    local want=$1 what=$2; shift 2
    start_node $HUB AMP_IAX_PORT=4570 AMP_CONTROL_SOCKET=$SOCK "$@"
    $RX "rpt cmd 999999 ilink 3 iax:radio@127.0.0.1:4571/999998,NONE" > /dev/null
    local got=""
    for i in $(seq 1 30); do
        got=$(grep -o "Call target 999998 capable/desired/assigned CODEC [0-9A-F/]*" $LOG/b.log | tail -1 | sed 's|.*/||')
        [ -n "$got" ] && break
        sleep 0.3
    done
    grep "CODECs offered" $LOG/node.log | sed 's/^.*CODECs/  A: CODECs/'
    grep "CODECs offered" $LOG/b.log | sed 's/^.*CODECs/  B: CODECs/'
    if [ "$got" = "$want" ]; then echo "  ok   $what ($got)"; else echo "  FAIL $what: got '$got', want $want"; fail; fi
    stop_node
    : > $LOG/b.log
}

echo "---- two hubs with the defaults: 48K linear"
start_b
sleep 3
link 0000000020000000 "hub to hub: 48K linear"

echo "---- to a hub without 48K linear: the next one both have"
start_b AMP_CODEC_SLIN48=OFF
sleep 3
link 0000000000008000 "to a node without 48K linear: 16K linear"
start_b AMP_CODEC_SLIN48=OFF AMP_CODEC_OPUS=ON
sleep 3
link 0000000400000000 "Opus at both ends, 48K linear only here: Opus" AMP_CODEC_OPUS=ON

echo "---- AMP_CODEC_PRIORITY"
start_b AMP_CODEC_G722=ON
sleep 3
link 0000000000001000 "A asks for G.722 first: G.722" AMP_CODEC_PRIORITY=g722,slin48,slin16
start_b AMP_CODEC_PRIORITY=slin16,ulaw
sleep 3
link 0000000000008000 "B without 48K linear in its list: 16K linear" 

kill $B_PID 2>/dev/null
finish
