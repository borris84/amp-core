#!/bin/bash
# amp-server's AMI, the same as amp-hub's: allmon3's conversation (XStat, SawStat, the
# ilink commands, a read-only user) with the server (999999, port 4570) linked to a hub
# (999998, port 4571); a permanent link made over AMI is kept in the server's links
# file and dialed again after a restart; and AMI follows the node number when the
# configuration changes it.
. /e2e/common.sh
if [ ! -x $SERVER ]; then echo "amp-server isn't built, skipping"; exit 0; fi
SOCK=/tmp/e2e/sami.sock
SB=/tmp/e2e/sami-b.sock
LINKS=/tmp/e2e/sami-links.json
AMI_USERS=/tmp/e2e/sami-ami.json
RX="$W/bin/amp-rx -s $SOCK"
RB="$W/bin/amp-rx -s $SB"
B_TARGET="iax:radio@127.0.0.1:4571/999998,NONE"
mkdir -p /tmp/e2e
rm -f $SOCK $SB $LINKS
cat > $AMI_USERS <<JSON
{"users": [{"username": "allmon", "secret": "s3cret", "permit": ["127.0.0.1"]},
           {"username": "viewer", "secret": "look", "write": false}]}
JSON
echo "tester secret" > /tmp/e2e/sami-auth.txt
cat > /tmp/e2e/sami.json <<JSON
{ "node": "999999", "password": "xxx", "iaxPort": "4570", "authFile": "/tmp/e2e/sami-auth.txt",
  "aslRegUrl": "http://127.0.0.1:9/", "aslStatUrl": "http://127.0.0.1:9/" }
JSON
cat > /tmp/e2e/run-sami.sh <<RUN
#!/bin/bash
cd /tmp/e2e
export AMP_AMI_USERS_FILE=$AMI_USERS AMP_AMI_BIND=127.0.0.1:5039 AMP_LINKS_FILE=$LINKS
exec $SERVER --config /tmp/e2e/sami.json --httpport 0 --iaxport 4570 --controlsocket $SOCK
RUN
chmod +x /tmp/e2e/run-sami.sh

env AMP_IAX_PORT=4571 AMP_NODE0_NUMBER=999998 AMP_CONTROL_SOCKET=$SB \
    AMP_LINKS_FILE=/tmp/e2e/sami-links-b.json $HUB > $LOG/hub-b.log 2>&1 &
B_PID=$!
connected() { $1 calls | grep -E "^$2 " | grep -vq connecting; }
wait_for() { local n=$1; shift; for i in $(seq 1 $((n * 2))); do "$@" && return 0; sleep 0.5; done; return 1; }

start_node /tmp/e2e/run-sami.sh
sleep 5
grep -E "AMI on|AMI not|Links file" $LOG/node.log | sed 's/^.*\(AMI\|Links\)/  log: \1/'
grep -q "AMI on 127.0.0.1:5039" $LOG/node.log && echo "  ok   AMI is up" || { tail -20 $LOG/node.log; fail; }

echo "==== The server links to the hub (control socket, ilink 3)"
$RX "rpt cmd 999999 ilink 3 $B_TARGET"
wait_for 10 connected "$RX" 999998 && echo "  ok   the server has 999998" || { $RX calls; fail; }
wait_for 5 connected "$RB" 999999 && echo "  ok   the hub has 999999" || { $RB calls; fail; }

echo "==== allmon3 over AMI"
python3 /e2e/ami-check.py 127.0.0.1 5039 999999 999998 || fail

echo "==== A permanent link over AMI (ilink 13): in the links file, dialed again after a restart"
python3 - <<'PY' || fail
import socket, uuid, sys
s = socket.create_connection(("127.0.0.1", 5039), timeout=5); s.recv(1024)
def cmd(c):
    s.sendall((c + " ActionID: %s\r\n\r\n" % uuid.uuid4()).encode())
    b = b""
    while not b.endswith(b"\r\n\r\n"):
        b += s.recv(4096)
    return b.decode()
cmd("ACTION: LOGIN\r\nUSERNAME: allmon\r\nSECRET: s3cret\r\nEVENTS: 0\r\n")
r = cmd("ACTION: COMMAND\r\nCOMMAND: rpt cmd 999999 ilink 13 iax:radio@127.0.0.1:4571/999998,NONE\r\n")
print("  " + [l for l in r.split("\r\n") if l and not l.startswith(("Response", "ActionID"))][0])
sys.exit(0 if "permanent" in r else 1)
PY
grep -q '"999998"' $LINKS && echo "  ok   in $LINKS" || { cat $LINKS; fail; }
start_node /tmp/e2e/run-sami.sh
wait_for 20 connected "$RX" 999998 && echo "  ok   linked again after the restart" || { $RX calls; 
    grep -iE "999998|link" $LOG/node.log | tail -12 | sed 's/^/  server: /'; tail -25 $LOG/hub-b.log | cut -c1-160 | sed 's/^/  hub: /'; fail; }

echo "==== The configuration changes the node number: AMI follows"
sed -i 's/"node": "999999"/"node": "999997"/' /tmp/e2e/sami.json
for i in $(seq 1 30); do $RX "rpt localnodes" | grep -q 999997 && break; sleep 0.5; done
python3 - <<'PY' || fail
import socket, uuid, sys
s = socket.create_connection(("127.0.0.1", 5039), timeout=5); s.recv(1024)
def cmd(c):
    s.sendall((c + " ActionID: %s\r\n\r\n" % uuid.uuid4()).encode())
    b = b""
    while not b.endswith(b"\r\n\r\n"):
        b += s.recv(4096)
    return b.decode()
cmd("ACTION: LOGIN\r\nUSERNAME: allmon\r\nSECRET: s3cret\r\nEVENTS: 0\r\n")
ok = True
r = cmd("ACTION: COMMAND\r\nCOMMAND: rpt localnodes\r\n")
print("  ok   rpt localnodes: 999997" if "999997" in r else "  FAIL rpt localnodes: " + r); ok &= "999997" in r
r = cmd("ACTION: RptStatus\r\nCOMMAND: XStat\r\nNODE: 999997\r\n")
good = "Response: Success" in r and "999998" in r
print("  ok   XStat for 999997 (999998 still linked)" if good else "  FAIL XStat: " + r); ok &= good
sys.exit(0 if ok else 1)
PY
kill $B_PID 2>/dev/null
finish
