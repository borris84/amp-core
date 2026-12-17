#!/bin/bash
# amp-load (the hub load test): calls come up, the audio of the ones talking
# reaches the others, the RESULT line and the CSV row; the calls are hung up at
# the end (another run right after gets all its places); and the hub's main loop
# timing with AMP_LOOP_STATS=ON; Opus complexity and its CPU; AMP_MAX_CALLS above 128.
. /e2e/common.sh
export AMP_HTTP_PORT=0 AMP_NET_TEST_BIND_ADDR4=0.0.0.0
LOAD=$W/bin/amp-load
CSV=/tmp/e2e/load.csv
mkdir -p /tmp/e2e; rm -f $CSV
start_node $HUB AMP_IAX_PORT=4570 AMP_LOOP_STATS=ON AMP_CODEC_PRIORITY=opus,slin48,slin16,g722,slin8,ulaw,g726
grep -q "The main loop's timing is logged every 10 s (AMP_LOOP_STATS)" $LOG/node.log && echo "  ok   AMP_LOOP_STATS logged" \
    || { echo "  FAIL"; fail; }

run() {  # name args... -> checks the RESULT line
    local name=$1; shift
    $LOAD 127.0.0.1:4570/999999 --seconds 12 --interval 5 --csv $CSV --label $name "$@" > $LOG/load-$name.log 2>&1
    local rc=$?
    grep -E "^STATUS|^RESULT|All .* calls up|Loop:" $LOG/load-$name.log | tail -4 | cut -c1-200 | sed 's/^/  out: /'
    R=$(grep "^RESULT" $LOG/load-$name.log)
    [ $rc = 0 ] || { echo "  FAIL rc=$rc"; tail -5 $LOG/load-$name.log; fail; return; }
    python3 - "$R" "$name" <<'PY' || fail
import sys
r = dict(kv.split("=", 1) for kv in sys.argv[1].split()[1:])
ok = r["outcome"] == "ok" and float(r["audio_pct_avg"]) >= 98 and int(r["ended"]) == 0 \
    and int(r["listeners"]) > 0 and int(r["up"]) == int(r["calls"])
print(("  ok   " if ok else "  FAIL ") + "%s: %s calls (%s), %s listening, %s%% of the audio on average, %s%% at worst" %
      (sys.argv[2], r["calls"], r["codec"], r["listeners"], r["audio_pct_avg"], r["audio_pct_min"]))
sys.exit(0 if ok else 1)
PY
}

echo "==== 30 calls (u-law), one talking: the other 29 hear it"
run ulaw1 --calls 30 --codec ulaw --talkers 1 --rate 20
grep -q "listeners=29 " $LOG/load-ulaw1.log && echo "  ok   29 listening" || { echo "  FAIL"; fail; }
echo "==== Right after: 30 calls (Opus), all talking (the first run's calls were hung up)"
run opusall --calls 30 --codec opus --talkers all --rate 20 --first-node 2001
grep -q "codec=opus talkers=30 " $LOG/load-opusall.log && grep -q "listeners=30 " $LOG/load-opusall.log \
    && echo "  ok   all 30 hear the others" || { echo "  FAIL"; fail; }

echo "==== The CSV, and the hub's loop timing"
[ $(wc -l < $CSV) = 3 ] && head -1 $CSV | grep -q "^time,label,outcome,calls,codec" \
    && echo "  ok   a header and two rows" || { echo "  FAIL"; cat $CSV; fail; }
grep -oE "Loop: .*" $LOG/node.log | tail -2 | sed 's/^/  hub: /'
grep -qE "Loop: [0-9.]+% busy, passes [0-9.]+ ms on average, slowest [0-9.]+ ms, [0-9]+ over 20 ms, 20 ms tick up to [0-9.]+ ms late" \
    $LOG/node.log && echo "  ok   the hub logs its loop timing" || { echo "  FAIL"; fail; }

echo "==== Opus complexity (AMP_OPUS_COMPLEXITY): 30 Opus calls all talking, the hub's loop at 9, 5 and 2"
grep -q "Opus encoding: complexity 9, 64000 bps" $LOG/node.log && echo "  ok   the default: complexity 9, 64 kbps" \
    || { echo "  FAIL"; grep -i opus $LOG/node.log; fail; }
for c in 9 5 2; do
    start_node $HUB AMP_IAX_PORT=4570 AMP_LOOP_STATS=ON AMP_CODEC_PRIORITY=opus AMP_OPUS_COMPLEXITY=$c AMP_OPUS_BITRATE=48
    grep -q "Opus encoding: complexity $c, 48000 bps" $LOG/node.log && echo "  ok   complexity $c, 48 kbps" \
        || { echo "  FAIL"; grep -i opus $LOG/node.log; fail; }
    run opus-c$c --calls 30 --codec opus --talkers all --rate 20 --first-node $((4000 + c * 100)) --seconds 25
    grep -oE "Loop: [0-9.]+% busy, passes [0-9.]+ ms on average" $LOG/node.log | tail -1 | sed "s/^/  hub at complexity $c: /"
done
start_node $HUB AMP_IAX_PORT=4570 AMP_OPUS_COMPLEXITY=high
grep -q "AMP_OPUS_COMPLEXITY isn't a number: high (Opus keeps complexity 9, 64000 bps)" $LOG/node.log \
    && echo "  ok   a bad value is reported and the default kept" || { echo "  FAIL"; grep -i opus $LOG/node.log; fail; }

echo "==== AMP_MAX_CALLS=300: 260 calls (u-law), one talking"
# (Past about 240 calls the list of nodes is too long for the queue to the stats
# thread: the stats read it from the counters instead, and nothing asserts)
start_node $HUB AMP_IAX_PORT=4570 AMP_MAX_CALLS=300 AMP_CODEC_PRIORITY=ulaw
grep -q "Call capacity: 300" $LOG/node.log && echo "  ok   300 calls" || { echo "  FAIL"; grep -i capacity $LOG/node.log; fail; }
grep -E "IAX socket buffers|IAX socket's" $LOG/node.log | sed 's/^.*\] */  hub: /'
grep -q "IAX socket buffers: receive" $LOG/node.log && echo "  ok   bigger socket buffers asked for" || { echo "  FAIL"; fail; }
run many --calls 260 --codec ulaw --talkers 1 --rate 50 --first-node 3001 --seconds 15
kill -0 $NODE_PID 2>/dev/null && echo "  ok   the hub is still running" || { echo "  FAIL the hub stopped"; fail; }
start_node $HUB AMP_IAX_PORT=4570 AMP_MAX_CALLS=5000
grep -q "AMP_MAX_CALLS=5000 isn't 2 to 1000: 128 it is" $LOG/node.log && grep -q "Call capacity: 128" $LOG/node.log \
    && echo "  ok   AMP_MAX_CALLS out of range: 128" || { echo "  FAIL"; grep -i "capacity\|MAX_CALLS" $LOG/node.log; fail; }

finish
