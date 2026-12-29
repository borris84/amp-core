#!/bin/bash
# APRS packets (hub), made with Direwolf's own gen_packets. ulaw callers:
#   3-6 s  1001 and 1002 each send a packet at the same time, and 1003 noise
#   18-21 s  1003 sends a packet by itself
# (the first two are announced in between, when nobody transmits)
# on 999999 (4570), with the DTMF mute and the noise check on. Two other hubs are for what 
# goes wrong: no Direwolf (4571), and one that ends at once (4572). A fourth (4573) ignores two of the callers.
. /e2e/common.sh
export AMP_HTTP_PORT=0 AMP_NET_TEST_BIND_ADDR4=0.0.0.0
ALOG=/tmp/e2e/log/aprs.csv
rm -rf /tmp/e2e/log
packet() {  # name text
    echo "$2" > /tmp/e2e/$1.txt
    gen_packets -r 48000 -a 25 -o /tmp/e2e/$1.wav /tmp/e2e/$1.txt > /dev/null 2>&1
    python3 -c "
import wave,sys
w=wave.open('/tmp/e2e/$1.wav'); d=w.readframes(w.getnframes())
assert w.getframerate()==48000 and w.getnchannels()==1 and w.getsampwidth()==2
open('/tmp/e2e/$1.raw','wb').write(bytes(48000)+d)
print('  $1: %.2f s' % (len(d)/96000))" || fail
}
packet p1 'N1AAA-9>APRS,WIDE1-1:!4237.14N/07120.83W>first, one'
packet p2 'N2BBB-7>APRS,WIDE2-1:!4100.00N/07300.00W-second'
packet p3 'N3CCC>APRS:!4200.50N/07200.25W#third'

env AMP_IAX_PORT=4571 AMP_CONTROL_SOCKET=/tmp/e2e/b.sock AMP_LINKS_FILE=/tmp/e2e/b.json AMP_APRS_LOG=/tmp/e2e/log/b.csv \
    AMP_DIREWOLF=/nowhere/direwolf $HUB > $LOG/hub-b.log 2>&1 &
B=$!
env AMP_IAX_PORT=4572 AMP_CONTROL_SOCKET=/tmp/e2e/c.sock AMP_LINKS_FILE=/tmp/e2e/c.json AMP_APRS_LOG=/tmp/e2e/log/c.csv \
    AMP_DIREWOLF=/bin/false $HUB > $LOG/hub-c.log 2>&1 &
C=$!
env AMP_IAX_PORT=4573 AMP_CONTROL_SOCKET=/tmp/e2e/d.sock AMP_LINKS_FILE=/tmp/e2e/d.json AMP_APRS_LOG=/tmp/e2e/log/d.csv \
    AMP_APRS_IGNORE=1001,1003 $HUB > $LOG/hub-d.log 2>&1 &
D=$!
start_node $HUB AMP_IAX_PORT=4570 AMP_CONTROL_SOCKET=/tmp/e2e/a.sock AMP_LINKS_FILE=/tmp/e2e/a.json \
    AMP_APRS_LOG=$ALOG AMP_DTMF_MUTE=ON AMP_NOISE_CHECK=ON AMP_NOISE_SEC=1 AMP_ASTDB_URL=OFF AMP_APRS_ANNOUNCE=ON
SCRIPT="0:1:talk=off,0:2:talk=off,0:3:talk=off,3:1:play=/tmp/e2e/p1.raw,3:2:play=/tmp/e2e/p2.raw,3:3:noise=hash"
SCRIPT="$SCRIPT,3:1:talk=on,3:2:talk=on,3:3:talk=on,6:1:talk=off,6:2:talk=off,6:3:talk=off"
SCRIPT="$SCRIPT,7:3:noise=off,18:3:play=/tmp/e2e/p3.raw,18:3:talk=on,21:3:talk=off"
calls() {  # name port base
    STREAM_CALLERS_PORT_BASE=$3 STREAM_CALLERS_CODEC=ulaw STREAM_CALLERS_RX_BUCKET_MS=500 STREAM_CALLERS_SCRIPT="$SCRIPT" \
        $W/bin/stream-callers-test 127.0.0.1:$2/999999 28 500,700,900 0.2 > $LOG/rx-$1.log 2>&1
}
calls a 4570 4620 & PA=$!
calls c 4572 4660 & PC=$!
calls b 4571 4640 & PB=$!
calls d 4573 4680 & PD=$!
sleep 9
[ $(pgrep -c -x direwolf) = 4 ] && echo "  ok   a Direwolf for each of the three (and one on the hub that ignores two)" || { echo "  FAIL $(pgrep -c -x direwolf)"; ps ax | grep -i dire; fail; }
wait $PA $PB $PC $PD
cat $ALOG
row() { grep -qE "$1" $ALOG && echo "  ok   $2" || { echo "  FAIL $2"; fail; }; }
head -1 $ALOG | grep -q "^chan,utime,isotime,source," && echo "  ok   the header" || fail
row "^1001,[0-9]+,[^,]*,N1AAA-9,.*,42\.619000,-71\.347167,.*\"first, one\"" "1001's packet"
row "^1002,[0-9]+,[^,]*,N2BBB-7,.*,41\.000000,-73\.000000,.*second" "1002's, at the same time"
row "^1003,[0-9]+,[^,]*,N3CCC,.*third" "1003's, after its noise"
[ $(wc -l < $ALOG) = 4 ] && echo "  ok   each one once" || { echo "  FAIL"; fail; }
grep -q "APRS: N1AAA-9 heard from 1001" $LOG/node.log && echo "  ok   and in the hub's log" || { echo "  FAIL"; fail; }

echo "==== AMP_APRS_IGNORE=1001,1003"
[ $(wc -l < /tmp/e2e/log/d.csv) = 2 ] && grep -q "^1002,.*N2BBB-7" /tmp/e2e/log/d.csv && echo "  ok   only 1002's packet" || 
    { echo "  FAIL"; cat /tmp/e2e/log/d.csv; fail; }

echo "==== The announcements"
grep "Playback:" $LOG/node.log | sed 's/^.*I: /  log: /'
for w in "N 1 A A A dash 9" "N 2 B B B dash 7" "N 3 C C C"; do
    [ $(grep -c "Playback: \"Attention! APRS beacon detected from $w\.\"" $LOG/node.log) = 1 ] && echo "  ok   $w" || { echo "  FAIL $w"; fail; }
done
grep "Playback:" $LOG/hub-c.log && { echo "  FAIL off by default"; fail; }
heard() { awk -v a=$2 -v b=$3 '$1 == "RX" && $3 == 1 && $2 >= a && $2 < b && $NF > -45' $LOG/rx-$1.log | wc -l; }
N=$(heard a 5000 6000); [ $N = 0 ] && echo "  ok   not while 1001 and 1002 are still transmitting" || { echo "  FAIL $N"; fail; }
N=$(heard a 6500 18000); [ $N -ge 8 ] && echo "  ok   after that ($N half seconds)" || { echo "  FAIL $N"; fail; }
N=$(heard c 6500 18000); [ $N = 0 ] && echo "  ok   nothing on the hub that has it off" || { echo "  FAIL $N"; fail; }

echo "==== The mix of the three, as one Direwolf would get it"
python3 - <<'PY'
import array, random
random.seed(1)
a, b = [array.array('h', open(f'/tmp/e2e/p{i}.raw', 'rb').read()) for i in (1, 2)]
n = max(len(a), len(b))
g = lambda x, i: x[i] if i < len(x) else 0
open('/tmp/e2e/mix.raw', 'wb').write(array.array('h', [max(-32768, min(32767, g(a, i) + g(b, i) + int(random.uniform(-6500, 6500)))) for i in range(n)]).tobytes() + bytes(48000))
PY
printf 'ADEVICE stdin null\nACHANNELS 1\nCHANNEL 0\nMODEM 1200\nAGWPORT 0\nKISSPORT 0\n' > /tmp/e2e/dw.conf
direwolf -c /tmp/e2e/dw.conf -t 0 -q d -r 48000 -L /tmp/e2e/mix.csv - < /tmp/e2e/mix.raw > /dev/null 2>&1
N=$(tail -n +2 /tmp/e2e/mix.csv 2>/dev/null | wc -l); echo "  $N of the 2 packets decoded from the mix"
[ $N -lt 2 ] && echo "  ok   that is what this is for" || { echo "  FAIL the test doesn't show anything"; fail; }

echo "==== No Direwolf, or one that doesn't work"
grep -q "no APRS: /nowhere/direwolf isn't there" $LOG/hub-b.log && echo "  ok   it says so" || { echo "  FAIL"; fail; }
grep "Direwolf for" $LOG/hub-c.log | sed 's/^.*E: /  log: /'
[ $(grep -c "has ended, no new one for" $LOG/hub-c.log) -ge 1 ] && [ $(grep -c "has ended, no new one for" $LOG/hub-c.log) -le 4 ] && 
    echo "  ok   it says so, and waits before the next one" || { echo "  FAIL"; fail; }
for n in b c; do
    [ "$(awk '$1 == "RX" && $3 == 1 && $2 >= 18000 && $2 < 21000 && $NF > -40' $LOG/rx-$n.log | wc -l)" -gt 1 ] && 
        echo "  ok   hub $n: the callers hear each other" || { echo "  FAIL hub $n"; fail; }
done
kill -9 $NODE_PID $D; NODE_PID=""; sleep 1
[ $(pgrep -c -x direwolf) = 0 ] && echo "  ok   the Direwolves end with the hub, even if it is killed" || { echo "  FAIL"; fail; }
kill $B $C
finish
