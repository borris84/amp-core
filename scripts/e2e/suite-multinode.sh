#!/bin/bash
# Several nodes on one IAX port (hub): 999999, 999998 and 999997 on 4570, each its own
# conference. Callers on each node; call 1 on 999999 sends 500 Hz, on 999998 700 Hz,
# on 999997 900 Hz (calls 2 and 3 on each node listen).
#   - each node's callers hear each other, and nothing from the other nodes
#   - 999999 links to 999998 (on the same port): now they hear each other, 999997 still not
#   - the control socket and AMI go to the node a command names; stats per node
. /e2e/common.sh
export AMP_HTTP_PORT=0 AMP_NET_TEST_BIND_ADDR4=0.0.0.0
SOCK=/tmp/e2e/multi.sock
RX="$W/bin/amp-rx -s $SOCK"
CALLERS=$W/bin/stream-callers-test
SLOG=/tmp/e2e/stats.log
mkdir -p /tmp/e2e
rm -f $SLOG
cat > /tmp/e2e/ami.json <<JSON
{"users": [{"username": "allmon", "secret": "s3cret"}]}
JSON
python3 /e2e/stats-stub.py 8099 $SLOG &
STUB_PID=$!

start_node $HUB AMP_IAX_PORT=4570 AMP_CONTROL_SOCKET=$SOCK \
    AMP_NODE1_NUMBER=999998 AMP_NODE1_PASSWORD=yyy AMP_NODE2_NUMBER=999997 \
    AMP_NODE1_GREETING="Node 1" AMP_NODE1_AMI_HIDE_KEYED=999999 \
    AMP_LINKS_FILE=/tmp/e2e/l0.json AMP_NODE1_LINKS_FILE=/tmp/e2e/l1.json AMP_NODE2_LINKS_FILE=/tmp/e2e/l2.json \
    AMP_ASL_STAT_URL=http://127.0.0.1:8099/uhandler.php AMP_ASL_STAT_INTERVAL_SEC=5 AMP_NODE2_ASL_STAT_URL=OFF \
    AMP_AMI_USERS_FILE=/tmp/e2e/ami.json AMP_AMI_BIND=127.0.0.1:5038
grep "nodes on one port" $LOG/node.log | sed 's/^.*I /  log: /'

echo "==== The control socket goes to the node a command names"
$RX "rpt localnodes" | tee $LOG/out.log
for n in 999999 999998 999997; do grep -q "^$n" $LOG/out.log || { echo "  FAIL $n not listed"; fail; }; done
$RX "rpt stats 999998" | head -1 | tee $LOG/out.log
grep -q "NODE 999998 STATISTICS" $LOG/out.log && echo "  ok   rpt stats 999998" || { echo "  FAIL"; fail; }
$RX "rpt stats 123" | grep -q "Unknown node number 123" && echo "  ok   an unknown node" || { echo "  FAIL"; fail; }

OFF="0:1:talk=off,0:2:talk=off,0:3:talk=off"
STREAM_CALLERS_RX_BUCKET_MS=500 STREAM_CALLERS_SCRIPT="$OFF,3:1:talk=on,6:1:talk=off,23:1:talk=on,26:1:talk=off" \
    $CALLERS 127.0.0.1:4570/999999 32 500,700,900 0.2 > $LOG/rx0.log 2>&1 &
P0=$!
STREAM_CALLERS_PORT_BASE=4720 STREAM_CALLERS_RX_BUCKET_MS=500 STREAM_CALLERS_SCRIPT="$OFF,8:1:talk=on,11:1:talk=off,28:1:talk=on,31:1:talk=off" \
    $CALLERS 127.0.0.1:4570/999998 32 700,500,900 0.2 > $LOG/rx1.log 2>&1 &
P1=$!
STREAM_CALLERS_PORT_BASE=4820 STREAM_CALLERS_RX_BUCKET_MS=500 STREAM_CALLERS_SCRIPT="$OFF,13:1:talk=on,16:1:talk=off" \
    $CALLERS 127.0.0.1:4570/999997 32 900,500,700 0.2 > $LOG/rx2.log 2>&1 &
P2=$!
for i in $(seq 1 60); do grep -q "All calls up" $LOG/rx0.log && grep -q "All calls up" $LOG/rx1.log && \
    grep -q "All calls up" $LOG/rx2.log && break; sleep 0.2; done
T0=$(date +%s.%N)
at() { local d=$(echo "$1 - ($(date +%s.%N) - $T0)" | bc); [ "${d:0:1}" != "-" ] && sleep $d; }

at 4
echo "==== Each node has its own callers"
for n in 999999 999998 999997; do
    c=$($RX "node $n calls" | grep -cE "^100[123] ")
    [ "$c" = "3" ] && echo "  ok   node $n: 3 calls" || { echo "  FAIL node $n: $c calls"; $RX "node $n calls"; fail; }
done
at 18
echo "==== 999999 links to 999998 on the same port"
$RX "rpt cmd 999999 ilink 3 iax:radio@127.0.0.1:4570/999998,NONE"
at 21
$RX "node 999999 calls" | grep -E "^999998 " && echo "  ok   999999 has 999998" || { echo "  FAIL"; $RX calls; fail; }
$RX "node 999998 calls" | grep -E "^999999 " && echo "  ok   999998 has 999999" || { echo "  FAIL"; fail; }
$RX "node 999997 calls" | grep -qE "^99999[89] " && { echo "  FAIL 999997 got it"; fail; } || echo "  ok   999997 isn't part of it"
echo "==== AMP_NODE1_AMI_HIDE_KEYED: 999998 never shows 999999 as transmitting"
cat > /tmp/e2e/saw.py <<'PY'
import socket, sys
s = socket.create_connection(("127.0.0.1", 5038), timeout=5)
s.recv(1024)
def cmd(c):
    s.sendall((c + " ActionID: x\r\n\r\n").encode())
    r = ""
    while not r.endswith("\r\n\r\n"):
        r += s.recv(4096).decode()
    return r
cmd("ACTION: LOGIN\r\nUSERNAME: allmon\r\nSECRET: s3cret\r\nEVENTS: 0\r\n")
failed = False
# (node, connected node, transmitting)
for a in sys.argv[1:]:
    node, conn, want = a.split(",")
    r = cmd(f"ACTION: RptStatus\r\nCOMMAND: SawStat\r\nNODE: {node}\r\n")
    l = [x.split() for x in r.split("\r\n") if x.startswith(f"Conn: {conn} ")]
    ok = len(l) == 1 and (l[0][2:] == ["0", "-1", "-1"] if want == "hidden" else l[0][2] == want)
    failed |= not ok
    print(("  ok   " if ok else "  FAIL ") + f"{node} shows {conn}: {want} {l}")
sys.exit(1 if failed else 0)
PY
at 24.5
python3 /tmp/e2e/saw.py 999999,1001,1 999998,999999,hidden || fail
$RX "node 999998 calls" | grep -E "^999999 .* yes " && echo "  ok   the hub's own list still shows it" || { echo "  FAIL"; $RX "node 999998 calls"; fail; }
at 29.5
python3 /tmp/e2e/saw.py 999998,1001,1 999998,999999,hidden 999999,999998,1 || fail
wait $P0 $P1 $P2

python3 - $LOG/rx0.log $LOG/rx1.log $LOG/rx2.log <<'PY' || fail
import sys
def load(path, cols):
    rx = {}
    for line in open(path):
        p = line.split()
        if p and p[0] == "RX":
            rx[(int(p[2]), int(p[1]) / 1000.0)] = {hz: float(x) for hz, x in zip(cols, p[3:])}
    return rx
N0 = load(sys.argv[1], [500, 700, 900]); N1 = load(sys.argv[2], [700, 500, 900]); N2 = load(sys.argv[3], [900, 500, 700])
failed = False
def level(rx, call, hz, t0, t1):
    v = [x[hz] for (c, t), x in rx.items() if c == call and t0 + 0.5 <= t < t1]
    return max(v) if v else -120.0
def heard(name, rx, call, hz, t0, t1, want):
    global failed
    l = level(rx, call, hz, t0, t1)
    ok = (l > -30) == want
    failed |= not ok
    print(("  ok   " if ok else "  FAIL ") + "%s call %d %s %d Hz (%.0f dB) %d-%d s" % (name, call, "hears" if want else "doesn't hear", hz, l, t0, t1))
print("---- separate conferences")
heard("999999", N0, 2, 500, 3, 7, True)
heard("999998", N1, 2, 500, 3, 7, False); heard("999997", N2, 2, 500, 3, 7, False)
heard("999998", N1, 2, 700, 8, 12, True)
heard("999999", N0, 2, 700, 8, 12, False); heard("999997", N2, 2, 700, 8, 12, False)
heard("999997", N2, 2, 900, 13, 17, True)
heard("999999", N0, 2, 900, 13, 17, False); heard("999998", N1, 2, 900, 13, 17, False)
print("---- 999999 and 999998 linked")
heard("999998", N1, 2, 500, 23, 27, True); heard("999997", N2, 2, 500, 23, 27, False)
heard("999999", N0, 2, 700, 28, 32, True); heard("999997", N2, 2, 700, 28, 32, False)
sys.exit(1 if failed else 0)
PY

echo "==== AMI (allmon3's multinodes): RptStatus for each node"
python3 - <<'PY' || fail
import socket, sys
s = socket.create_connection(("127.0.0.1", 5038), timeout=5)
s.recv(1024)
def cmd(c):
    s.sendall((c + " ActionID: x\r\n\r\n").encode())
    r = ""
    while not r.endswith("\r\n\r\n"):
        r += s.recv(4096).decode()
    return r
failed = False
def check(ok, msg):
    global failed
    print(("  ok   " if ok else "  FAIL ") + msg); failed |= not ok
check("Success" in cmd("ACTION: LOGIN\r\nUSERNAME: allmon\r\nSECRET: s3cret\r\nEVENTS: 0\r\n"), "login")
for node in ("999999", "999998", "999997"):
    r = cmd(f"ACTION: RptStatus\r\nCOMMAND: XStat\r\nNODE: {node}\r\n")
    check(r.startswith("Response: Success") and f"Node: {node}" in r, f"XStat for {node}")
r = cmd("ACTION: RptStatus\r\nCOMMAND: XStat\r\nNODE: 123\r\n")
check("unknown or missing node" in r, "XStat for a node that isn't here")
r = cmd("ACTION: COMMAND\r\nCOMMAND: rpt localnodes\r\n")
check(r.count("Output: 99999") == 3, "Command rpt localnodes")
sys.exit(1 if failed else 0)
PY

echo "==== Stats: each node reports on its own (999997 not at all: AMP_NODE2_ASL_STAT_URL=OFF)"
sleep 7
for n in 999999 999998; do
    grep -q "node=$n" $SLOG && echo "  ok   $n reported" || { echo "  FAIL $n not reported"; head -3 $SLOG; fail; }
done
grep -q "node=999997" $SLOG && { echo "  FAIL 999997 was reported"; fail; } || echo "  ok   999997 not reported"
grep -q "Node 999997: not reported to the stats server" $LOG/node.log && echo "  ok   (and the log says so)" || fail
kill $STUB_PID
finish
