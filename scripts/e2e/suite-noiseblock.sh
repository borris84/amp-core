#!/bin/bash
# The noise check when a node that was dropped calls again, three hubs at the same time:
#   A (4570): dropped after 2, no block. 1001 is dropped, calls again, talks (it stays) and
#             is dropped after the next noise
#   B (4571): dropped after 1 and blocked for a minute. 1001 is refused until it is unblocked
#             by command, 1002 until the minute is over
#   C (4572): the same, but 1001 is a hub: it isn't blocked
. /e2e/common.sh
export AMP_HTTP_PORT=0 AMP_NET_TEST_BIND_ADDR4=0.0.0.0 AMP_ASTDB_URL=OFF AMP_NOISE_CHECK=ON AMP_NOISE_SEC=1
export STREAM_CALLERS_ALLOW_END=1
T=$W/bin/stream-callers-test
D=/tmp/e2e
start_node $HUB AMP_IAX_PORT=4570 AMP_CONTROL_SOCKET=$D/nb-a.sock AMP_NOISE_STRIKES=2 AMP_NOISE_WARNING='Too noisy.'
env AMP_IAX_PORT=4571 AMP_CONTROL_SOCKET=$D/nb-b.sock AMP_NOISE_STRIKES=1 AMP_NOISE_BLOCK_MIN=1 \
    AMP_NOISE_CLIP_SEC=0 $HUB > $LOG/hub-b.log 2>&1 &
PB=$!
env AMP_IAX_PORT=4572 AMP_CONTROL_SOCKET=$D/nb-c.sock AMP_NOISE_STRIKES=1 AMP_NOISE_HUB_STRIKES=1 AMP_NOISE_BLOCK_MIN=1 \
    AMP_NOISE_HUB_DROP_WARNING='Hub, goodbye. $block.' $HUB > $LOG/hub-c.log 2>&1 &
PC=$!
sleep 3
ok() { echo "  ok   $1"; }
bad() { echo "  FAIL $1"; FAILS=$((FAILS + 1)); }
has() { grep -qF "$2" $1 && ok "$3" || bad "$3"; }
count() { grep -cF "$2" $1; }
A=$LOG/node.log B=$LOG/hub-b.log C=$LOG/hub-c.log
rx() { local h=$1; shift; $W/bin/amp-rx -s $D/nb-$h.sock "$@"; }
# call <port> <first node> <local port> <sec> <script>
call() { STREAM_CALLERS_FIRST=$2 STREAM_CALLERS_PORT_BASE=$3 STREAM_CALLERS_SCRIPT="$5" timeout $(($4 + 15)) \
    $T 127.0.0.1:$1/999999 $4 500 0.2 > $LOG/call-$3.log 2>&1; }
# Waits (up to $4 s) until $2 is in the log $1 at least $3 times
until_log() { for i in $(seq 1 $(($4 * 5))); do [ $(count $1 "$2") -ge $3 ] && return 0; sleep 0.2; done; return 1; }
ONCE="0:1:talk=off,1:1:noise=hash,2:1:talk=on,5:1:talk=off"

(
FAILS=0
call 4570 1001 4620 30 "$ONCE,7:1:talk=on,10:1:talk=off" &
until_log $A "1001 has been told, dropped" 1 40 && ok "A: dropped after 2" || bad "A: dropped after 2"
rx a noise | tee $D/nb-out
grep -q "^1001: noise 2 times, the last 1 minute ago$" $D/nb-out && ok "A: it is in the list, not blocked" || bad "A: the list"
call 4570 1001 4660 40 "0:1:talk=off,1:1:talk=on,4:1:talk=off,9:1:noise=hash,10:1:talk=on,13:1:talk=off" &
sleep 9
rx a calls | grep -q "^1001 " && ok "A: it may call again and talk" || bad "A: it may call again"
[ $(count $A "1001 has been told, dropped") -eq 1 ] && ok "A: and isn't dropped for its old noise" || bad "A: dropped at once"
until_log $A "1001 has been told, dropped" 2 30 && ok "A: dropped after the next noise" || bad "A: dropped after the next noise"
has $A "muted until it stops transmitting (3 of 2)" "A: that was the third"
exit $FAILS
) > $LOG/a.out 2>&1 & JA=$!

(
FAILS=0
call 4571 1001 4700 25 "$ONCE" &
call 4571 1002 4720 25 "$ONCE" &
until_log $B "1001 may not connect for 1 minute" 1 50 && ok "B: 1001 is blocked" || bad "B: 1001 is blocked"
has $B "You are now being disconnected. You can connect again in 1 minute." "B: it is told for how long"
until_log $B "1002 may not connect for 1 minute" 1 20 && ok "B: 1002 is blocked" || bad "B: 1002 is blocked"
t0=$(date +%s)
rx b noise | tee $D/nb-out-b
grep -q "^1001: noise 1 time, .* blocked for 1 minute more$" $D/nb-out-b && ok "B: the list" || bad "B: the list"
call 4571 1001 4740 4 "0:1:talk=off" & call 4571 1002 4760 4 "0:1:talk=off" &
until_log $B "refused: 1001 is blocked for noise for 1 minute more" 1 8 && ok "B: 1001 is refused" || bad "B: 1001 is refused"
until_log $B "refused: 1002 is blocked for noise" 1 8 && ok "B: 1002 is refused" || bad "B: 1002 is refused"
rx b "noise unblock 1001" | tee $D/nb-out-b
n=$(count $B "started node 1001")
call 4571 1001 4780 6 "0:1:talk=off" &
until_log $B "started node 1001" $((n + 1)) 8 && ok "B: 1001 is let in when it's unblocked" || bad "B: 1001 after the command"
while [ $(($(date +%s) - t0)) -lt 62 ]; do sleep 1; done
n=$(count $B "started node 1002")
call 4571 1002 4800 4 "0:1:talk=off" &
until_log $B "started node 1002" $((n + 1)) 8 && ok "B: 1002 is let in when its minute is over" || bad "B: 1002 after a minute"
exit $FAILS
) > $LOG/b.out 2>&1 & JB=$!

(
FAILS=0
LINKS="0:1:links=T2101/T2102/T2103/T2104"
call 4572 1001 4820 25 "$LINKS,$ONCE" &
until_log $C "1001 has been told, dropped" 1 40 && ok "C: the hub is dropped" || bad "C: the hub is dropped"
has $C "Hub, goodbye. 0 minutes." "C: \$block is 0 for it"
# (its list of nodes isn't here this time: it is still known as a hub)
call 4572 1001 4840 25 "$ONCE" &
until_log $C "1001 has been told, dropped" 2 40 && ok "C: it may call again, and is dropped again" || bad "C: it may call again"
has $C "(2 of 1, a hub with 4 behind it)" "C: it is still known as a hub"
grep -qE "1001 may not connect for|refused:" $C && bad "C: a hub was blocked" || ok "C: it is never blocked"
exit $FAILS
) > $LOG/c.out 2>&1 & JC=$!
for p in $JA $JB $JC; do wait $p; FAILS=$((FAILS + $?)); done
cat $LOG/a.out $LOG/b.out $LOG/c.out
echo "---- the logs"
for h in A B C; do grep -hE "Noise|noise check|refused" ${!h} | sed -E "s/^.*(Noise|Node 999999: noise|Call [0-9]+ to)/  $h: \1/"; done
kill $PB $PC 2>/dev/null
finish
