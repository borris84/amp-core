#!/bin/bash
# Who a parrot caller is told about ("L" text): nobody, unless it's in the listen channel 
# (DTMF 0 in and out) or it's a conference parrot.
. /e2e/common.sh
export AMP_HTTP_PORT=0 AMP_NET_TEST_BIND_ADDR4=0.0.0.0 AMP_PARROT_SESSION_LIMIT_SEC=0 AMP_PARROT_LISTEN=ON \
    AMP_PARROT_LISTEN_PROMPT= STREAM_CALLERS_PRINT_LINKS=1 STREAM_CALLERS_ALLOW_END=1
CALLERS=$W/bin/stream-callers-test
OFF="0:1:talk=off,0:2:talk=off,0:3:talk=off"
start_node $PARROT AMP_IAX_PORT=4570
env AMP_IAX_PORT=4571 AMP_PARROT_MODE=CONFERENCE AMP_CONTROL_SOCKET=/tmp/e2e/pl-b.sock $PARROT > $LOG/conf.log 2>&1 &
PB=$!
env AMP_IAX_PORT=4572 AMP_PROGRAM_ROOT=/tmp/e2e AMP_CONTROL_SOCKET=/tmp/e2e/pl-c.sock $PARROT > $LOG/prog.log 2>&1 &
PC=$!
sleep 3
# (3 goes into the listen channel at 12 s and out at 26 s)
STREAM_CALLERS_SCRIPT="$OFF,1:1:links=T5001,12:3:dtmf=0,26:3:dtmf=0" $CALLERS 127.0.0.1:4570/999999 40 500,700,900 0.2 > $LOG/a.log 2>&1 &
A=$!
STREAM_CALLERS_PORT_BASE=4720 STREAM_CALLERS_SCRIPT="$OFF,1:1:links=T5001" $CALLERS 127.0.0.1:4571/999999 16 500,700,900 0.2 > $LOG/b.log 2>&1 &
B=$!
STREAM_CALLERS_PORT_BASE=4780 STREAM_CALLERS_SCRIPT="$OFF,1:1:links=T5001" $CALLERS 127.0.0.1:4572/999999 16 500,700,900 0.2 > $LOG/c.log 2>&1 &
C=$!
wait $A $B $C
# All the lists that a call got, one after the other (the same one again isn't counted)
lists() { grep "^LINKS $2 " $LOG/$1.log | sed 's/.*\[\(.*\)\].*/\1/' | while read -r l; do echo "$l" | tr ',' '\n' | sort | paste -sd,; done | uniq | paste -sd' '; }
want() {  # log call "lists" what
    local got=$(lists $1 $2)
    [ "$got" = "$3" ] && echo "  ok   $4: [$got]" || { echo "  FAIL $4: [$got] (want [$3])"; fail; }
}
for l in a b c; do grep -q "All calls up" $LOG/$l.log && echo "  ok   $l: all up" || { echo "  FAIL $l: not up"; fail; }; done
want a 1 "" "a parrot caller"
want a 2 "" "another"
[ "$(lists a 3 | sed 's/^ *//;s/ *$//')" = "T1001,T1002,T5001" ] && echo "  ok   the listener, while it listens" || { echo "  FAIL listener: [$(lists a 3)]"; fail; }
[ "$(grep "^LINKS 3 " $LOG/a.log | tail -1)" = "LINKS 3 []" ] && echo "  ok   and an empty list when it is back in the parrot" || { echo "  FAIL"; grep "^LINKS 3" $LOG/a.log; fail; }
for c in "1 T1002,T1003" "2 T1001,T1003,T5001" "3 T1001,T1002,T5001"; do
    set -- $c
    [ "$(grep "^LINKS $1 " $LOG/b.log | tail -1 | sed 's/.*\[\(.*\)\].*/\1/' | tr ',' '\n' | sort | paste -sd,)" = $2 ] && 
        echo "  ok   conference parrot, $1: $2" || { echo "  FAIL conference, $1"; grep "^LINKS" $LOG/b.log; fail; }
    grep "^LINKS $1 " $LOG/c.log | grep -v '\[\]' && { echo "  FAIL program mode, $1"; fail; } || echo "  ok   program mode, $1: nobody"
done
kill $PB $PC 2>/dev/null
finish
