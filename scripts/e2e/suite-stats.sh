#!/bin/bash
# What the parrot and the hub report to the ASL stats server: keyups, TX time,
# kerchunks, time outs, commands, keyed/keytime and the node list. Every call
# is counted on its own, so callers that talk at the same time add up. A stand-in 
# for the stats server (stats-stub.py) records what arrives.
. /e2e/common.sh
export AMP_IAX_PORT=4570 AMP_HTTP_PORT=0 AMP_NET_TEST_BIND_ADDR4=0.0.0.0
CALLERS=$W/bin/stream-callers-test
SLOG=/tmp/e2e/stats.log
STATS="python3 /e2e/stats-check.py"
STAT_ENV="AMP_ASL_STAT_URL=http://127.0.0.1:8099/uhandler.php AMP_ASL_STAT_INTERVAL_SEC=10"
mkdir -p /tmp/e2e
python3 /e2e/stats-stub.py 8099 $SLOG &
STUB_PID=$!
sleep 1
wait_report() {  # seconds: waits for a report that comes after now
    local n=$(grep -c totalkeyups $SLOG 2>/dev/null || true); n=${n:-0}
    for i in $(seq 1 $(($1 * 2))); do
        [ "$(grep -c totalkeyups $SLOG 2>/dev/null || true)" -gt "$n" ] 2>/dev/null && return 0
        sleep 0.5
    done
    echo "no new report in $1 s"; return 1
}

echo "==== 1. Parrot: nothing has happened yet"
rm -f $SLOG
start_node $PARROT $STAT_ENV AMP_PARROT_SESSION_LIMIT_SEC=0
wait_report 30 || fail
$STATS report $SLOG totalkeyups=0:0 totaltxtime=0:0 totalkerchunks=0:0 timeouts=0:0 \
    totalexecdcommands=0:0 keyed=0:0 keytime=0:0 nodes=empty apprptvers=starts:asl-parrot- || fail

echo "==== 2. Parrot: two callers talk together for exactly 10 s (want 20 s, not 10)"
T0=$(date +%s)
STREAM_CALLERS_TALK_SEC=10 STREAM_CALLERS_DTMF=2 $CALLERS 127.0.0.1:4570/999999 18 500,700 0.2 > $LOG/callers.log 2>&1 || { cat $LOG/callers.log | tail -5; fail; }
grep -E "^(callers done|FAIL)" $LOG/callers.log
wait_report 30 || fail
$STATS report $SLOG totalkeyups=2:2 totaltxtime=19:21 totalkerchunks=0:0 timeouts=0:0 \
    totalexecdcommands=1:1 keyed=0:0 nodes=has:T1001 nodes=has:T1002 || fail
echo "---- the key/unkey reports sent while they talked"
$STATS keyposts $SLOG $(( $(date +%s) - T0 + 5 )) || fail

echo "==== 3. Parrot: a 0.2 s transmission is a kerchunk"
# (a new port: the calls above are still up, and would take this one's audio)
STREAM_CALLERS_PORT_BASE=4640 STREAM_CALLERS_TALK_SEC=0.2 $CALLERS 127.0.0.1:4570/999999 8 900 0.2 > $LOG/callers.log 2>&1 || fail
wait_report 30 || fail
$STATS report $SLOG totalkeyups=3:3 totalkerchunks=1:1 totaltxtime=19:22 keyed=0:0 || fail
stop_node

echo "==== 4. Parrot: the session limit isn't a time out (12 s limit, two calls)"
# (a time out in the stats is a transmission that went on too long, as app_rpt's
# time-out timer: the parrot's is 10 minutes, too long to test here)
rm -f $SLOG
start_node $PARROT $STAT_ENV AMP_PARROT_SESSION_LIMIT_SEC=12
# They just sit there: the limit is only enforced while a session is idle
STREAM_CALLERS_SILENT=1 STREAM_CALLERS_ALLOW_END=1 $CALLERS 127.0.0.1:4570/999999 22 500,700 0.2 > $LOG/callers.log 2>&1
wait_report 30 || fail
$STATS report $SLOG timeouts=0:0 || fail
[ $(grep -c "Timing out call" $LOG/node.log) = 2 ] && echo "  ok   both sessions were ended" || fail
stop_node

echo "==== 5. Hub: two callers talk together for exactly 10 s, one runs *70"
rm -f $SLOG
start_node $HUB $STAT_ENV
# (the hub's service thread waits 10 s before it starts)
wait_report 40 || fail
STREAM_CALLERS_TALK_SEC=10 STREAM_CALLERS_DTMF='*70' $CALLERS 127.0.0.1:4570/999999 18 500,700 0.2 > $LOG/callers.log 2>&1 || { tail -5 $LOG/callers.log; fail; }
wait_report 25 || fail
$STATS report $SLOG totalkeyups=2:2 totaltxtime=19:21 totalkerchunks=0:0 timeouts=0:0 \
    totalexecdcommands=1:1 keyed=0:0 nodes=has:T1001 nodes=has:T1002 apprptvers=starts:amp-hub- || fail
finish
