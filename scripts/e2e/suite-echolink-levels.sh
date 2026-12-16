#!/bin/bash
# EchoLink: a permanent link to a station (ilink 13 on EchoLink's node) connects, and
# again after the station says goodbye, after it goes quiet (the 60 s timeout), and
# after the hub is restarted.
# EchoLink levels: a 1 kHz tone at -16 dBFS (peak) from an IAX caller on the conference
# (999999) reaches an EchoLink station (GSM, on node 1999) within 1 dB of -16, and the
# same tone from the station reaches the IAX caller within 1 dB, for each CODEC.
# Then the limiter (AMP_ECHOLINK_LIMITER): a tone over its ceiling comes out at the
# ceiling, both ways, and one under it is left alone.
. /e2e/common.sh
export AMP_HTTP_PORT=0 AMP_NET_TEST_BIND_ADDR4=0.0.0.0 AMP_CODEC_G722=ON AMP_CODEC_OPUS=ON AMP_CODEC_SLIN48=ON
SOCK=/tmp/e2e/ell.sock
RX="$W/bin/amp-rx -s $SOCK"
CALLERS=$W/bin/stream-callers-test
ST=$W/bin/echolink-station-test
mkdir -p /tmp/e2e
cat > /tmp/e2e/ell-stations.txt <<TXT
N0HUB-L|999001|127.0.0.1|Test hub
K1AAA|111111|127.0.0.2|Station one
TXT
python3 /e2e/echolink-dir-stub.py 5200 /tmp/e2e/ell-stations.txt /tmp/e2e/ell-dir.log &
STUB_PID=$!
sleep 0.5
PORT=5100

hub() {  # [VAR=value ...] (KEEP_LINKS=1: the links file stays)
    [ -z "${KEEP_LINKS:-}" ] && rm -f /tmp/e2e/ell-links.json /tmp/e2e/ell-links-1999.json
    start_node $HUB AMP_IAX_PORT=4570 AMP_CONTROL_SOCKET=$SOCK AMP_LINKS_FILE=/tmp/e2e/ell-links.json \
        AMP_NODE1_LINKS_FILE=/tmp/e2e/ell-links-1999.json \
        AMP_NODE1_NUMBER=1999 AMP_ECHOLINK_NODE=1999 AMP_ECHOLINK_CALL=N0HUB-L AMP_ECHOLINK_PASSWORD=pw \
        AMP_ECHOLINK_SERVERS=127.0.0.1 AMP_ECHOLINK_BIND=127.0.0.1 "$@"
    for i in $(seq 1 30); do grep -q "stations in the directory" $LOG/node.log && break; sleep 0.2; done
    $RX "rpt cmd 999999 ilink 13 1999" > /dev/null
    for i in $(seq 1 50); do $RX "node 999999 calls" | grep -q "^1999 " && break; sleep 0.2; done
}

# levels <codec> <IAX tone dBFS> <station tone dBFS>: the IAX caller talks 4-10 s, the
# station 12-18 s; prints "<what the station heard> <what the IAX caller heard>", in dBFS
# (peak) at 1 kHz, each the average of the steady part
levels() {
    PORT=$((PORT + 10))
    local amp=$(python3 -c "print(10 ** ($2 / 20.0))")
    STREAM_CALLERS_PORT_BASE=$PORT STREAM_CALLERS_CODEC=$1 STREAM_CALLERS_RX_BUCKET_MS=500 STREAM_CALLERS_ALLOW_END=1 \
        STREAM_CALLERS_SCRIPT="0:1:talk=off,4:1:talk=on,10:1:talk=off" \
        $CALLERS 127.0.0.1:4570/999999 22 1000 $amp > $LOG/iax.log 2>&1 &
    local cp=$!
    for i in $(seq 1 60); do grep -q "All calls up" $LOG/iax.log && break; sleep 0.2; done
    TONE_DBFS=$3 $ST 127.0.0.2 127.0.0.1 K1AAA 21 1000 "0.3:connect,12:talk=on,18:talk=off" > $LOG/k1.log 2>&1
    wait $cp
    python3 - $LOG/k1.log $LOG/iax.log <<'PY'
import sys
st = [float(l.split()[2]) for l in open(sys.argv[1]) if l.startswith("RX ") and 5500 <= int(l.split()[1]) < 9500]
# (the mean square of a sine is 3 dB under its peak)
iax = [float(l.split()[3]) + 3.01 for l in open(sys.argv[2])
       if l.startswith("RX ") and l.split()[2] == "1" and 13500 <= int(l.split()[1]) < 17500]
avg = lambda v: sum(v) / len(v) if v else -120.0
print("%.2f %.2f" % (avg(st), avg(iax)))
PY
}
# within <measured> <wanted> <dB>
within() { python3 -c "import sys; sys.exit(not abs($1 - ($2)) <= $3)"; }

echo "==== -16 dBFS each way, within 1 dB"
hub
for codec in ulaw slin16 g722 slin48 opus; do
    read toEl toIax < <(levels $codec -16 -16)
    echo "  $codec: IAX -> EchoLink $toEl dBFS, EchoLink -> IAX $toIax dBFS"
    within $toEl -16 1 && within $toIax -16 1 && echo "  ok   $codec within 1 dB both ways" || fail
done

echo "==== The limiter at -5 dBFS (AMP_ECHOLINK_LIMITER=ON): -1 dBFS comes out at -5, both ways"
hub AMP_ECHOLINK_LIMITER=ON
grep -oE "EchoLink: limiter.*" $LOG/node.log | sed 's/^/  log: /'
read toEl toIax < <(levels slin16 -1 -1)
echo "  IAX -> EchoLink $toEl dBFS, EchoLink -> IAX $toIax dBFS"
within $toEl -5 0.6 && within $toIax -5 0.6 && echo "  ok   limited to -5 both ways" || fail
read toEl toIax < <(levels slin16 -16 -16)
echo "  -16: IAX -> EchoLink $toEl dBFS, EchoLink -> IAX $toIax dBFS"
within $toEl -16 1 && within $toIax -16 1 && echo "  ok   under the ceiling: left alone" || fail

echo "==== AMP_ECHOLINK_LIMITER_DBFS=-10"
hub AMP_ECHOLINK_LIMITER=ON AMP_ECHOLINK_LIMITER_DBFS=-10
read toEl toIax < <(levels ulaw -3 -3)
echo "  IAX -> EchoLink $toEl dBFS, EchoLink -> IAX $toIax dBFS"
within $toEl -10 0.6 && within $toIax -10 0.6 && echo "  ok   limited to -10 both ways" || fail

echo "==== Off (the default): -1 dBFS goes through"
hub
read toEl toIax < <(levels slin16 -1 -1)
echo "  IAX -> EchoLink $toEl dBFS, EchoLink -> IAX $toIax dBFS"
within $toEl -1 1 && within $toIax -1 1 && echo "  ok   not limited" || fail

echo "==== A permanent link to a station: ilink 13 3111111 on node 1999"
hub
connects() { grep -c CONNECTED $1; }
$ST 127.0.0.2 127.0.0.1 K1AAA 22 1000 "12:bye" > $LOG/k1.log 2>&1 &
SP=$!
$RX "rpt cmd 1999 ilink 13 3111111" > /dev/null
sleep 4
[ "$(connects $LOG/k1.log)" = 1 ] && echo "  ok   connected" || { cat $LOG/k1.log; fail; }
grep -q '"3111111"' /tmp/e2e/ell-links-1999.json && echo "  ok   in node 1999's links file" || { cat /tmp/e2e/ell-links-1999.json; fail; }
wait $SP
grep -E "BYE|CONNECTED" $LOG/k1.log | sed 's/^/  k1: /'
[ "$(connects $LOG/k1.log)" = 2 ] && echo "  ok   connected again after it said goodbye" || fail
echo "---- the station goes quiet (the hub doesn't hear from it for 60 s), then comes back"
# (connected: not just being called)
elup() { $RX "echolink status" | grep K1AAA | grep -qv connecting; }
waitup() { for i in $(seq 1 $1); do elup && return 0; sleep 0.5; done; return 1; }
$ST 127.0.0.2 127.0.0.1 K1AAA 120 1000 "" > $LOG/k1b.log 2>&1 &
SP=$!
waitup 60 && echo "  ok   connected" || fail
kill -STOP $SP
for i in $(seq 1 90); do elup || break; sleep 1; done
grep -E "EchoLink: K1AAA" $LOG/node.log | tail -1 | sed 's/^/  log: /'
grep -q "K1AAA (3111111) disconnected: not heard from" $LOG/node.log && echo "  ok   dropped when it went quiet" || fail
kill -CONT $SP
waitup 80 && echo "  ok   and connected again when it came back" || fail
kill $SP 2>/dev/null; wait $SP 2>/dev/null
echo "---- the hub is restarted: the link is made again"
$ST 127.0.0.2 127.0.0.1 K1AAA 60 1000 "" > $LOG/k1c.log 2>&1 &
SP=$!
KEEP_LINKS=1 hub
waitup 80 && $RX "echolink status" | grep -q "K1AAA.*(we called)" && echo "  ok   connected after the restart" || { $RX "echolink status"; fail; }
kill $SP 2>/dev/null; wait $SP 2>/dev/null
finish
