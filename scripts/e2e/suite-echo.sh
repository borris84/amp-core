#!/bin/bash
# The parrot's real time echo (DTMF 6): its prompt, then what the caller sends
# comes straight back (how soon is measured), with no recording; DTMF 6 again is
# back to the parrot. The same from the hub's parrot (*76), and AMP_PARROT_ECHO=OFF.
. /e2e/common.sh
export AMP_IAX_PORT=4570 AMP_HTTP_PORT=0 AMP_NET_TEST_BIND_ADDR4=0.0.0.0 AMP_PARROT_SESSION_LIMIT_SEC=0
CALLERS=$W/bin/stream-callers-test
PORT=4950

# listen <script> <seconds>: RX lines in 20 ms (ms, call, dB at 1000 Hz, dB of everything), by 
# the node's timestamps (arrival bunches frames together now and then, leaving buckets empty)
listen() {
    PORT=$((PORT + 10))
    STREAM_CALLERS_PORT_BASE=$PORT STREAM_CALLERS_SCRIPT="0:1:talk=off,$1" STREAM_CALLERS_ALLOW_END=1 \
        STREAM_CALLERS_RX_BUCKET_MS=20 STREAM_CALLERS_RX_BY_STAMP=1 $CALLERS 127.0.0.1:4570/999999 $2 1000 0.2 > $LOG/callers.log 2>&1
    grep "^RX " $LOG/callers.log > $LOG/rx.log
}
# delay <talk from s> <to s>: ms from the start of talking to the first 1000 Hz back,
# and the share of the 20 ms blocks after that (to the end of talking) that have it
delay() {
    awk -v a=$1 -v b=$2 '$3 == 1 && $2 >= a * 1000 && $2 < b * 1000 + 500 && $4 > -30 {
        if (first == "") first = $2; if ($2 < b * 1000) n++ }
        END { if (first == "") { print "  nothing came back"; exit 1 }
              d = first - a * 1000; want = (b * 1000 - first) / 20
              printf "  back after %d ms, then in %d of %d blocks\n", d, n, want
              exit !(d <= 160 && n >= want * 0.95) }' $LOG/rx.log
}
# heard <from s> <to s>: any 1000 Hz at all
heard() {
    awk -v a=$1 -v b=$2 '$3 == 1 && $2 >= a * 1000 && $2 < b * 1000 && $4 > -30 { n++ }
        END { exit !(n > 0) }' $LOG/rx.log
}

echo "==== DTMF 6: the prompt, the echo, DTMF 6 again"
start_node $PARROT
# (the greeting is over well before 14 s; the prompt by 20 s)
listen "14:1:dtmf=6,20:1:talk=on,24:1:talk=off,27:1:dtmf=6,32:1:talk=on,34:1:talk=off" 42
grep -E "real time echo|echoing|TTS request|Record start" $LOG/node.log | cut -c1-120 | sed 's/^/  log: /'
grep -q "Parrot real time echo (DTMF 6): jitter buffer 60 ms" $LOG/node.log && echo "  ok   on by default, 60 ms" || fail
grep -q 'TTS request: "Real time echo mode."' $LOG/node.log && echo "  ok   said: Real time echo mode." || fail
grep -q "echoing (jitter buffer 60 ms)" $LOG/node.log && echo "  ok   echoing after the prompt" || fail
delay 20 24 && echo "  ok   comes straight back, all of it" || fail
heard 24.5 27 && { echo "  heard something after the talking stopped"; fail; } || echo "  ok   nothing after (no playback)"
[ $(grep -c "Record start" $LOG/node.log) = 1 ] && echo "  ok   no recording while echoing" || fail
grep -q 'TTS request: "Back to the parrot."' $LOG/node.log && echo "  ok   6 again: Back to the parrot." || fail
heard 35 41 && echo "  ok   the parrot plays back again" || fail
stop_node

echo "==== AMP_PARROT_ECHO_JITTER_MS=200: later"
start_node $PARROT AMP_PARROT_ECHO_JITTER_MS=200
listen "14:1:dtmf=6,20:1:talk=on,23:1:talk=off" 26
awk '$3 == 1 && $2 >= 20000 && $4 > -30 { print $2 - 20000; exit }' $LOG/rx.log > $LOG/d.txt
echo "  back after $(cat $LOG/d.txt) ms"
[ -s $LOG/d.txt ] && [ $(cat $LOG/d.txt) -ge 180 ] && [ $(cat $LOG/d.txt) -le 300 ] && echo "  ok   about 200 ms" || fail
stop_node

echo "==== A summary file that says nothing for echo: it starts at once"
cat > $LOG/summary.json <<'EOF'
{ "blocks": { "echo": [""], "parrot.back": ["Parrot again."] } }
EOF
start_node $PARROT AMP_PARROT_SUMMARY_FILE=$LOG/summary.json
listen "14:1:dtmf=6,16:1:talk=on,18:1:talk=off,20:1:dtmf=6" 25
grep -q 'TTS request: "Real time echo mode."' $LOG/node.log && fail || echo "  ok   nothing said"
delay 16 18 && echo "  ok   echoing" || fail
grep -q 'TTS request: "Parrot again."' $LOG/node.log && echo "  ok   parrot.back from the file" || fail
stop_node

echo "==== AMP_PARROT_ECHO=OFF: 6 does nothing"
start_node $PARROT AMP_PARROT_ECHO=OFF
listen "14:1:dtmf=6,16:1:talk=on,18:1:talk=off" 25
grep -q "Real time echo requested, but it is not enabled" $LOG/node.log && echo "  ok   ignored" || fail
heard 16 18.2 && { echo "  echoed"; fail; } || echo "  ok   no echo"
heard 18.5 24 && echo "  ok   the parrot played it back" || fail
stop_node

echo "==== The hub's parrot (*76, then 6)"
start_node $HUB
listen "1:1:dtmf=*76,16:1:dtmf=6,22:1:talk=on,25:1:talk=off,27:1:dtmf=6" 32
grep -E "parrot|real time echo|echoing" $LOG/node.log | cut -c1-120 | sed 's/^/  log: /'
grep -q "echoing (jitter buffer 60 ms)" $LOG/node.log && echo "  ok   echoing" || fail
delay 22 25 && echo "  ok   comes straight back" || fail
grep -q "leaving the real time echo" $LOG/node.log && echo "  ok   6 again: back to the parrot" || fail
stop_node

echo "==== The hub's parrot says the level, and # goes back to the conference"
# (a sine at 0.2: its peak is about -14 and its average -17. By the average that is 
# critically high; by the peak it would be very low)
start_node $HUB
listen "1:1:dtmf=*76,20:1:talk=on,23:1:talk=off,36:1:dtmf=#" 41
grep -E 'TTS request: "Peak is .*Average is .*Level is critically high\.' $LOG/node.log | tail -1 | cut -c1-160
grep -qE 'TTS request: "Peak is .*Average is .*Level is critically high\.' $LOG/node.log && echo "  ok   peak, average, level" || { grep "TTS request" $LOG/node.log; fail; }
grep -q "Ready to record" $LOG/node.log && ! grep -qiE "unregistered|Stand by" $LOG/node.log && echo "  ok   straight to Ready to record" || fail
grep -q "leaving the parrot" $LOG/node.log && grep -q 'TTS request: "Parrot off."' $LOG/node.log && echo "  ok   # leaves the parrot" || fail
finish
