#!/bin/bash
# The parrot's calibration tone (DTMF 4): a steady sine at its level until DTMF 4
# again or its time limit, nothing else in it. A caller listens for 1000 Hz (its
# own tone, which it never sends) and reports what it hears each second.
. /e2e/common.sh
export AMP_IAX_PORT=4570 AMP_HTTP_PORT=0 AMP_NET_TEST_BIND_ADDR4=0.0.0.0 AMP_PARROT_SESSION_LIMIT_SEC=0
CALLERS=$W/bin/stream-callers-test
PORT=4900

# listen <script> <seconds>: RX lines (ms, call, dB at 1000 Hz, dB of everything)
listen() {
    PORT=$((PORT + 10))
    STREAM_CALLERS_PORT_BASE=$PORT STREAM_CALLERS_SCRIPT="0:1:talk=off,$1" STREAM_CALLERS_ALLOW_END=1 \
        $CALLERS 127.0.0.1:4570/999999 $2 1000 0.2 > $LOG/callers.log 2>&1
    grep "^RX " $LOG/callers.log > $LOG/rx.log
}
# level <from s> <to s> <min dB> <max dB>: the 1000 Hz column, and the tone is all there is
level() {
    awk -v a=$1 -v b=$2 -v lo=$3 -v hi=$4 '$3 == 1 && $2 >= a * 1000 && $2 < b * 1000 {
        n++; if ($4 < lo || $4 > hi || $5 - $4 > 0.5) bad++; s = s " " sprintf("%.1f", $4) }
        END { print "  " a "-" b " s:" s; exit !(n > 0 && bad == 0) }' $LOG/rx.log
}
quiet() {  # <from s> <to s>: nothing at all (the parrot sends nothing, or silence)
    awk -v a=$1 -v b=$2 '$3 == 1 && $2 >= a * 1000 && $2 < b * 1000 && $5 > -60 { bad++; print "  heard: " $0 }
        END { exit bad > 0 }' $LOG/rx.log
}

echo "==== DTMF 4 starts it, DTMF 4 again stops it"
start_node $PARROT
# (the greeting is over well before 14 s)
listen "14:1:dtmf=4,22:1:dtmf=4" 30
grep -E "Calibration tone" $LOG/node.log | cut -c1-120 | sed 's/^/  log: /'
grep -q "Calibration tone start (1000 Hz, -16.0 dBFS, up to 60 s)" $LOG/node.log && echo "  ok   started" || fail
# -16 dBFS peak is -19 dB as a mean square
level 16 21 -19.6 -18.4 && echo "  ok   1000 Hz at -16 dBFS (peak), nothing else in it" || fail
grep -q "Calibration tone end (DTMF 4)" $LOG/node.log && echo "  ok   stopped by DTMF 4" || fail
quiet 24 29 && echo "  ok   and quiet after" || fail
stop_node

echo "==== It stops by itself (AMP_PARROT_CAL_TONE_SEC=5), at another level"
start_node $PARROT AMP_PARROT_CAL_TONE_SEC=5 AMP_PARROT_CAL_TONE_DBFS=-10
listen "14:1:dtmf=4" 26
grep -E "Calibration tone" $LOG/node.log | cut -c1-120 | sed 's/^/  log: /'
level 15 18 -13.6 -12.4 && echo "  ok   -10 dBFS" || fail
grep -q "Calibration tone end (after 5 s)" $LOG/node.log && echo "  ok   stopped after 5 s" || fail
quiet 21 25 && echo "  ok   and quiet after" || fail
stop_node

echo "==== The fade: no click at either end"
# (in 20 ms buckets, one frame each: about 150 for 3 s, 145 to 160 allowed. By the parrot's timestamps, not by arrival, which
# bunches frames together now and then and left buckets empty. The first and the last block of the tone are
# quieter than the steady tone, it fades in and out, and no block is louder than it)
start_node $PARROT AMP_PARROT_CAL_TONE_SEC=3
STREAM_CALLERS_RX_BUCKET_MS=20 STREAM_CALLERS_RX_BY_STAMP=1 listen "14:1:dtmf=4" 22
awk '$3 == 1 && $2 >= 14000 && $4 > -60' $LOG/rx.log > $LOG/tone.log
echo "  first: $(head -1 $LOG/tone.log | cut -d' ' -f4 | cut -c1-6) dB, then $(sed -n 3p $LOG/tone.log | cut -d' ' -f4 | cut -c1-6); last: $(tail -1 $LOG/tone.log | cut -d' ' -f4 | cut -c1-6) dB ($(wc -l < $LOG/tone.log) blocks)"
awk 'NR == 1 { first = $4 } { if ($5 > -18.5) loud++; last = $4; n++ }
     END { exit !(n >= 145 && n <= 160 && first < -21 && last < -21 && loud == 0) }' $LOG/tone.log \
    && echo "  ok   fades in and out, and is never louder than the tone" || fail
finish
