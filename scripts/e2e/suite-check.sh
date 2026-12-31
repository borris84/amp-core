#!/bin/bash
# "amp-hub --check" and "amp-server --check" (NodeCheck): what they find in the settings, about the 
# registration, the address, DNS and whether the node can be called. AllStarLink is a stand-in
# (asl-stub.py).
. /e2e/common.sh
unset AMP_NODE0_NUMBER AMP_NODE0_PASSWORD AMP_ASL_STAT_URL AMP_IAX_AUTHMODE AMP_IAX_PROTO
echo -e "nameserver 127.0.0.1\noptions timeout:1 attempts:1" > /etc/resolv.conf
rm -f $LOG/asl-mode
python3 /e2e/asl-stub.py > $LOG/asl.log 2>&1 &
STUB_PID=$!
export AMP_CHECK_CONNTEST_HTTP=http://127.0.0.1:8100/ip,http://localhost:8100/ip AMP_CHECK_CONNTEST_UDP=127.0.0.1:8101
export AMP_CHECK_STATS_API=http://127.0.0.1:8100/stats/ AMP_CHECK_NODEPROBE=http://127.0.0.1:8100/probe/
OUT=$LOG/check.txt
has() { if grep -qF -- "$1" $OUT; then echo "  ok   $1"; else echo "  FAIL not there: $1"; fail; fi; }
hasnt() { if grep -qF -- "$1" $OUT; then echo "  FAIL there: $1"; fail; else echo "  ok   without: $1"; fi; }
status() { if [ $1 = $2 ]; then echo "  ok   exit status $1"; else echo "  FAIL exit status $1 (want $2)"; fail; fi; }

echo "==== every setting in the sources is known to the check"
python3 - <<'PY' || fail
import glob, re, sys
known = set(re.findall(r'"([A-Z0-9_]+)"', re.search(r"KNOWN = \{(.*?)\};", open("/core/src/NodeCheck.cpp").read(), re.S)[1]))
used = {}
files = glob.glob("/hub/src/*.cpp") + glob.glob("/server/src/*.cpp") + glob.glob("/core/src/*.cpp") + glob.glob("/core/src/*.h")
for f in files:
    s = open(f, errors="replace").read()
    for m in re.findall(r'"AMP_([A-Z0-9_]*[A-Z0-9])"', s):
        used.setdefault(re.sub(r"^NODE\d_", "", m), f)
    if f == "/hub/src/main.cpp":
        for m in re.findall(r'(?:env|env\.str|env\.getInt|env\.get|isOn|list|sec)\("([A-Z0-9_]+)"', s) + re.findall(r'env(?:\.|->)(?:str|getInt|get)\("([A-Z0-9_]+)"', s):
            used.setdefault(re.sub("^AMP_", "", m), f)
for f in ("/hub/etc/amp-hub.env",):
    for m in re.findall(r"^#?AMP_([A-Z0-9_]+)=", open(f).read(), re.M):
        used.setdefault(re.sub(r"^NODE\d_", "", m), f)
missing = {k: f for k, f in used.items() if k not in known and not k.startswith(("CHECK_", "ICECAST", "NODE"))}
print("  %d settings" % len(used), "missing: %s" % missing if missing else "ok")
sys.exit(1 if missing else 0)
PY

echo "==== hub: one node is right, one is refused, one is registered by somebody else too"
cat > $LOG/hub.env <<ENV
# a comment
AMP_NODE0_NUMBER=2001
AMP_NODE0_PASSWORD=right
AMP_NODE1_NUMBER=2002
AMP_NODE1_PASSWORD="wrong"
AMP_NODE2_NUMBER=2003
AMP_NODE2_PASSWORD='right'
AMP_NODE3_NUMBER=1999
AMP_IAX_PORT=4570
AMP_IAX_PROTO=IPV4
AMP_IAX_AUTHMODE=REQUIRED
AMP_ASL_REG_URL=http://127.0.0.1:8100/
AMP_ASL_STAT_URL=http://127.0.0.1:9/
AMP_CONTROL_SOCKET=$LOG/hub.sock
ENV
chmod 640 $LOG/hub.env
$HUB --check --env $LOG/hub.env --node 2001 > $OUT; status $? 1
has "ERROR: amp-hub isn't running."
start_node $HUB $(grep -v '^#' $LOG/hub.env | tr -d "\"'") AMP_HTTP_PORT=0
for i in $(seq 40); do [ $(grep -c '^register 200[123]' $LOG/asl.log) -ge 3 ] && break; sleep 0.5; done
sleep 1
START=$(date +%s)
$HUB --check --env $LOG/hub.env > $OUT; status $? 1
echo "  (it took $(( $(date +%s) - START )) s)"
sed 's/^/    /' $OUT
has "OK: amp-hub listens on UDP port 4570 (IAX)"
has "OK: The address of this computer on the internet is 203.0.113.5"
has "OK: The clock of this computer is right"
has "Node 1999 is a private node"
has "The server sees it at 203.0.113.5:4570"
has "OK: Other nodes can call this one, at 203.0.113.5 port 4570 (it answered in 17 ms)"
has "ERROR: Not registered: the registration server refused it (HTTP 200): 2002 not registered: wrong password"
has "ERROR: AllStarLink last saw this node registered 3 days ago"
has "ERROR: This node isn't in AllStarLink's DNS"
has "WARNING: Other nodes find this one at 192.0.2.77, but the address of this computer is 203.0.113.5"
has "ERROR: AllStarLink has port 4999 for this node, but the settings say 4570"
has "ERROR: Other nodes can't call this one, at 192.0.2.77 port 4999: no answer"
has "It was tested where AllStarLink says that the node is, which isn't this computer"
hasnt "Other nodes call it at port"
hasnt "right\""
hasnt "is the last"
echo "---- only the one that is right"
$HUB --check --env $LOG/hub.env --node 2001 > $OUT; status $? 0
hasnt "Node 2002"
$HUB --check --env $LOG/hub.env --node 2009 > $OUT; status $? 2
has "Node 2009 isn't one of the nodes here"
echo "---- as JSON"
$HUB --check --json --env $LOG/hub.env > $OUT; status $? 1
python3 -c "
import json; d = json.load(open('$OUT'))
assert d['schema'] == 1 and d['result'] == 'error' and [s['node'] for s in d['sections']] == [None, None, '2001', '2002', '2003'], d
assert d['counts']['error'] == sum(f['level'] == 'error' for s in d['sections'] for f in s['findings'])" && echo "  ok   the JSON" || fail
echo "---- rpt show registrations"
$W/bin/amp-rx -s $LOG/hub.sock "rpt show registrations" | tee $OUT | sed 's/^/    /'
[ $(grep -c " Registered$" $OUT) = 2 ] || fail
has "3 HTTP registrations."
echo "---- a shared address (CGNAT), and a clock that is wrong"
echo cgnat > $LOG/asl-mode; $HUB --check --env $LOG/hub.env --node 2001 > $OUT; status $? 0
has "WARNING: The registration goes out from 203.0.113.5, but IAX from 198.51.100.9"
echo clock > $LOG/asl-mode; $HUB --check --env $LOG/hub.env --node 2001 > $OUT; status $? 1
grep -q "The clock of this computer is \(599\|60[0-9]\) seconds ahead" $OUT && echo "  ok   the clock" || { cat $OUT; fail; }
rm $LOG/asl-mode
stop_node

echo "==== hub: mistakes in the settings"
echo '{"users": [ {"username": "a", "secret": "b"}
  {"username": "c"} ]}' > $LOG/users.json
cat > $LOG/bad.env <<ENV
AMP_NODE0_NUMBER=2001
AMP_NODE0_PASSWORD=right
AMP_NODE1_PASSWORD=hidden1
export AMP_MAX_CALLS=64
AMP_IAX_PORT=4570
AMP_IAX_PORT=4570
AMP_NOISE_CHEK=ON
AMP_NODE0_DTMF_MUTE=on
AMP_NODE0_GRETING="hello"
AMP_LOOP_CHECK=OFF # not now
AMP_ICECAST_1_BITRAT=64
AMP_ASL_REG_URL=http://127.0.0.1:8100/
AMP_AMI_USERS_FILE=$LOG/users.json
AMP_PIPER_DIR="/etc
hidden2
OTHER=1
ENV
chmod 644 $LOG/bad.env
$HUB --check --env $LOG/bad.env > $OUT; status $? 1
sed -n '/^Settings/,/^$/p' $OUT | sed 's/^/    /'
has "Everybody on this computer can read"
has "AMP_NODE1_PASSWORD is there, but AMP_NODE1_NUMBER isn't"
has "Line 4 of $LOG/bad.env isn't a setting"
has "AMP_IAX_PORT is there twice"
has "Is it AMP_NOISE_CHECK?"
has "AMP_NODE0_DTMF_MUTE is \"on\""
has "Is it AMP_NODE0_GREETING?"
has "(AMP_LOOP_CHECK) has a comment after the value"
has "Is it AMP_ICECAST_1_BITRATE?"
has "isn't valid JSON, at line 2."
has "(AMP_PIPER_DIR): the closing quote is missing"
hasnt hidden1; hasnt hidden2; hasnt OTHER
echo "---- the file as we ship it, and one that isn't there"
sed 's/^AMP_IAX_PORT=.*/&/' /hub/etc/amp-hub.env > $LOG/shipped.env; chmod 640 $LOG/shipped.env
$HUB --check --env $LOG/shipped.env > $OUT; status $? 1
has "The node number is still the example (999999)"
hasnt "there is no setting"
$HUB --check --env /tmp/nothing.env > $OUT; status $? 2
has "can't be read: No such file"
echo "---- another program has the port"
python3 -c "
import socket, time
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); s.bind(('0.0.0.0', 4570)); time.sleep(8)" & 
sleep 1; $HUB --check --env $LOG/hub.env --node 2001 > $OUT; status $? 1
has "ERROR: UDP port 4570 is taken by python3"
wait $!

if [ -x $SERVER ]; then
    echo "==== server"
    cat > $LOG/server.json <<JSON
{ "node": "2001", "password": "right", "iaxPort": "4570", "callsign": "N0CALL", "aslRegUrl": "http://127.0.0.1:8100/", 
  "aslStatUrl": "http://127.0.0.1:9/", "aslAudioDevice": "usbaud 9-9" }
JSON
    export AMP_CONTROL_SOCKET=$LOG/server.sock
    (cd $LOG; exec $SERVER --config $LOG/server.json --httpport 8085 --httppwd pw > $LOG/node.log 2>&1) &
    NODE_PID=$!
    for i in $(seq 40); do [ $(grep -c '^register 2001' $LOG/asl.log) -ge 2 ] && break; sleep 0.5; done
    sleep 1
    $SERVER --check --config $LOG/server.json > $OUT; status $? 1
    sed 's/^/    /' $OUT
    has "OK: amp-server listens on UDP port 4570 (IAX)"
    has "ERROR: The sound card (usbaud 9-9) isn't there"
    has "WARNING: No carrier detect device is chosen"
    has "OK: Registered "
    has "OK: Other nodes can call this one"
    echo "---- from the web page"
    curl -s -u user:pw -X POST http://127.0.0.1:8085/node-check > $OUT
    python3 -c "
import json; d = json.load(open('$OUT')); f = [x for s in d['sections'] for x in s['findings']]
assert d['tool'] == 'amp-server' and any(x['id'] == 'node.registration_state' and x['level'] == 'ok' for x in f), d
assert any(x['id'] == 'config.device_missing' for x in f) and d['counts']['error'] == 1, d" && echo "  ok   the same there" || fail
    [ $(curl -s -o /dev/null -w '%{http_code}' -X POST http://127.0.0.1:8085/node-check) = 401 ] && echo "  ok   not without the password" || fail
    echo "---- stopped: the control socket's file is gone"
    kill -TERM $NODE_PID; sleep 1
    [ ! -e $LOG/server.sock ] && echo "  ok   gone" || { echo "  FAIL still there"; fail; }
    NODE_PID=""
    echo '{ "node": "2001",
  "password": "right"
  "iaxPort": "4570" }' > $LOG/server.json
    $SERVER --check --config $LOG/server.json > $OUT; status $? 2
    has "isn't valid JSON, at line 3."
fi
finish
