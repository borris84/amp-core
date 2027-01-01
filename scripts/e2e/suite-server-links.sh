#!/bin/bash
# amp-server's web page: permanent links (added, listed, kept by Disconnect All,
# removed) and app login (ASL002: the server has no node number, and calls nodes
# with an AllStarLink call sign and password, a token for each call). The server
# (port 4570, web page on 8082) calls a hub (999998, port 4571) that takes app
# calls; appauth-stub.py stands in for the ASL API, both the token requests and
# the hub's validation. Then the page itself, in Chromium (links-ui-check.py).
. /e2e/common.sh
if [ ! -x $SERVER ]; then echo "amp-server isn't built, skipping"; exit 0; fi
SB=/tmp/e2e/slinks-b.sock
RB="$W/bin/amp-rx -s $SB"
CFG=/tmp/e2e/slinks.json
LINKS=/tmp/e2e/slinks-links.json
STUBLOG=/tmp/e2e/slinks-appauth.log
WEB=http://127.0.0.1:8082
APP_TARGET="iax:allstar-public@127.0.0.1:4571/999998,NONE"
RADIO_TARGET="iax:radio@127.0.0.1:4571/999998,NONE"
mkdir -p /tmp/e2e
rm -f $SB $LINKS $STUBLOG

ok() { local m=$1; shift; "$@" && echo "  ok   $m" || { echo "  FAIL $m"; fail; }; }
no() { ! "$@"; }
wait_for() { local n=$1; shift; for i in $(seq 1 $((n * 2))); do "$@" && return 0; sleep 0.5; done; return 1; }
logged() { grep -qE "$1" $LOG/node.log; }
hub_logged() { grep -qE "$1" $LOG/hub-b.log; }
hub_has() { $RB calls | grep -E "^$1 " | grep -vq connecting; }
post() { curl -s -X POST -H 'Content-Type: application/json' -d "$2" $WEB/$1; }
links() { curl -s $WEB/links; }
link_state() {  # node -> its state on the page
    links | python3 -c "import json,sys; print(next((l['state'] for l in json.load(sys.stdin)['links'] if l['node']=='$1'), ''))"
}
requests() { grep -c '"kind": "request"' $STUBLOG 2>/dev/null || echo 0; }

python3 /e2e/appauth-stub.py 8099 $STUBLOG &
STUB_PID=$!
env AMP_IAX_PORT=4571 AMP_NODE0_NUMBER=999998 AMP_CONTROL_SOCKET=$SB AMP_HTTP_PORT=0 \
    AMP_IAX_APPAUTH=ON AMP_APPAUTH_URL=http://127.0.0.1:8099/validate \
    AMP_LINKS_FILE=/tmp/e2e/slinks-links-b.json $HUB > $LOG/hub-b.log 2>&1 &
B_PID=$!

cat > $CFG <<JSON
{ "loginMode": "app", "appCallsign": "n0call ", "appPassword": "goodpass",
  "appTokenUrl": "http://127.0.0.1:8099/v1/appauth/request",
  "node": "", "password": "", "iaxPort": "4570",
  "aslRegUrl": "http://127.0.0.1:9/", "aslStatUrl": "http://127.0.0.1:9/" }
JSON
cat > /tmp/e2e/run-slinks.sh <<RUN
#!/bin/bash
cd /tmp/e2e
export AMP_LINKS_FILE=$LINKS
exec $SERVER --config $CFG --httpport 8082 --iaxport 4570 --controlsocket OFF
RUN
chmod +x /tmp/e2e/run-slinks.sh

start_node /tmp/e2e/run-slinks.sh
wait_for 10 logged "App login: calls go as" || true

echo "==== App login: set up"
ok "logged: calls go as N0CALL" logged "App login: calls go as N0CALL \(no node number\)"
# (the service thread reads the configuration 10 s after the start)
ok "not registered" wait_for 15 logged "App login: not registered with AllStarLink"
CLIENT_ID=$(python3 -c "import json; print(json.load(open('$CFG')).get('appClientId',''))")
ok "a client ID was made and kept: $CLIENT_ID" python3 -c "import uuid,sys; u=uuid.UUID('$CLIENT_ID'); sys.exit(u.version != 4)"
ok "the password isn't logged" no grep -q goodpass $LOG/node.log
curl -s $WEB/config-load > $LOG/cfg.json
ok "the page isn't given the password" python3 -c "import json,sys; c=json.load(open('$LOG/cfg.json')); sys.exit(not (c['appPassword']=='' and c['appPasswordSet'] is True))"

echo "==== A call from the page goes as an app"
post status-pressed "{\"action\": \"call\", \"node\": \"$APP_TARGET\"}"
ok "the hub has N0CALL" wait_for 15 hub_has N0CALL
ok "it came in as an app call" hub_logged "App call to 999998 from N0CALL"
ok "its token was good" hub_logged "app token valid for N0CALL"
ok "the server asked for a token" logged "asking AllStarLink for an app token for N0CALL"
python3 - $STUBLOG "$CLIENT_ID" <<'PY' || fail
import json, sys
reqs = [json.loads(l) for l in open(sys.argv[1]) if '"request"' in l]
r = reqs[-1]
ok = r["username"] == "N0CALL" and r["client_id"] == sys.argv[2] and r["password_ok"] and \
    r["content_type"] == "application/json" and r["path"] == "/v1/appauth/request"
print(("  ok   " if ok else "  FAIL ") + "the token request: %s" % {k: r[k] for k in ("username", "client_id", "password_ok", "content_type")})
sys.exit(not ok)
PY
N=$(requests)
post status-pressed '{"action": "dropall"}' > /dev/null
ok "Disconnect All drops it" wait_for 10 no hub_has N0CALL
post status-pressed "{\"action\": \"call\", \"node\": \"$APP_TARGET\"}"
ok "called again" wait_for 15 hub_has N0CALL
ok "with a new token (one a call)" test "$(requests)" = "$((N + 1))"
post status-pressed '{"action": "dropall"}' > /dev/null
wait_for 10 no hub_has N0CALL

echo "==== What ASL3 wants in an app call: the extension s, and the node as the caller's number"
python3 /e2e/app-new-check.py 4573 999997 & CHECK_PID=$!
sleep 1
post status-pressed "{\"action\": \"call\", \"node\": \"iax:allstar-public@127.0.0.1:4573/999997,NONE\"}"
ok "the NEW is right" wait $CHECK_PID
post status-pressed '{"action": "dropall"}' > /dev/null
sleep 2

echo "==== Permanent links from the page (app login)"
curl -s $WEB/links | tee $LOG/links.json; echo
ok "available, none yet" python3 -c "import json,sys; d=json.load(open('$LOG/links.json')); sys.exit(not (d['available'] and d['links']==[]))"
post links-change "{\"action\": \"add\", \"node\": \"$APP_TARGET\", \"mode\": \"T\"}" | tee $LOG/out.json; echo
ok "added" grep -q '"ok":true' $LOG/out.json
ok "in the links file" grep -q 999998 $LINKS
ok "connected" wait_for 15 bash -c "[ \"\$(curl -s $WEB/links | grep -o connected)\" ]"
ok "the hub has N0CALL" wait_for 5 hub_has N0CALL
post status-pressed '{"action": "dropall"}' > /dev/null
sleep 2
ok "Disconnect All leaves it" hub_has N0CALL
ok "logged" logged "Web page: Disconnecting 0 connections \(permanent links stay\)"
post links-change "{\"action\": \"add\", \"node\": \"999998\", \"mode\": \"R\"}" | tee $LOG/out.json; echo
ok "made monitor" test "$(links | python3 -c "import json,sys; print(json.load(sys.stdin)['links'][0]['mode'])")" = R
post links-change '{"action": "add", "node": "", "mode": "T"}' | tee $LOG/out.json; echo
ok "no node: said so" grep -q '"Give a node number."' $LOG/out.json
post links-change '{"action": "remove", "node": "999998"}' | tee $LOG/out.json; echo
ok "removed" grep -q '"ok":true' $LOG/out.json
ok "dropped" wait_for 10 no hub_has N0CALL
ok "out of the file" no grep -q 999998 $LINKS
sleep 10
ok "not dialed again" no hub_has N0CALL

echo "==== A wrong password: no token, no call"
python3 - $CFG <<'PY'
import json, sys
c = json.load(open(sys.argv[1])); c["appPassword"] = "badpass"
json.dump(c, open(sys.argv[1], "w"), indent=4)
PY
sleep 3
post status-pressed "{\"action\": \"call\", \"node\": \"$APP_TARGET\"}"
ok "logged why" wait_for 10 logged "Call to 999998: no app token: AllStarLink didn't accept the call sign and password"
ok "the hub has no call" no hub_has N0CALL

echo "==== A save from the page with the password empty keeps it"
post config-save '{"appPassword": "", "appPasswordSet": true}' > /dev/null
ok "kept" python3 -c "import json,sys; c=json.load(open('$CFG')); sys.exit(not (c['appPassword']=='badpass' and 'appPasswordSet' not in c))"
post config-save '{"appPassword": "goodpass"}' > /dev/null
sleep 3
ok "a new one is taken" python3 -c "import json,sys; sys.exit(json.load(open('$CFG'))['appPassword'] != 'goodpass')"

echo "==== DTMF from the page: to a node, to this one, and *4"
dtmf() { post dtmf "$1" | tee $LOG/out.json; echo; }
said() { grep -qF "\"message\":\"$1" $LOG/out.json; }
# What the hub got since the last time
HUB_N=0
hub_digits() { grep "DTMF Press" $LOG/hub-b.log | tail -n +$((HUB_N + 1)) | awk '{printf "%s", $NF}'; }
hub_got() { [ "$(hub_digits)" = "$1" ]; }
hub_next() { HUB_N=$(grep -c "DTMF Press" $LOG/hub-b.log); }
dtmf '{"digits": "0", "node": ""}'
ok "nothing connected: said so" said "Nothing was sent: no node is connected."
post links-change "{\"action\": \"add\", \"node\": \"$APP_TARGET\", \"mode\": \"T\"}" > /dev/null
wait_for 15 hub_has N0CALL
hub_next
dtmf '{"digits": "*70 a#", "node": ""}'
ok "sent to the connected node" said "Sent *70A# to 999998."
ok "the hub has them, in order" wait_for 5 hub_got "*70A#"
hub_next
dtmf '{"digits": "4", "node": "999998"}'
ok "to a node by its number" wait_for 5 hub_got 4
hub_next
dtmf '{"digits": "4", "node": "2000"}'
ok "not to one that isn't connected" said "Nothing was sent: node 2000 isn't connected"
dtmf '{"digits": "12x", "node": ""}'
ok "only digits" said "Nothing was sent: only 0 to 9"
dtmf '{"digits": "111", "node": "local"}'
ok "a command for this node needs *" said "Nothing was sent: commands for this node start with *."
dtmf '{"digits": "*40", "node": "local"}'
ok "one with it is taken" said "Sent *40 to this node."
sleep 1
ok "and isn't sent to the hub" hub_got ""
post links-change '{"action": "remove", "node": "999998"}' > /dev/null

echo "==== The page (Chromium): permanent links and the login settings"
post links-change "{\"action\": \"add\", \"node\": \"$APP_TARGET\", \"mode\": \"T\"}" > /dev/null
wait_for 15 hub_has N0CALL
python3 /e2e/links-ui-check.py $WEB $LOG/links-shots || fail
post links-change '{"action": "remove", "node": "999998"}' > /dev/null

echo "==== Node login: the same permanent links, as a node"
python3 - $CFG <<'PY'
import json, sys
c = json.load(open(sys.argv[1])); c["loginMode"] = "node"; c["node"] = "999999"; c["password"] = "xxx"
json.dump(c, open(sys.argv[1], "w"), indent=4)
PY
start_node /tmp/e2e/run-slinks.sh
ok "no app login" no logged "App login: calls go as"
post links-change "{\"action\": \"add\", \"node\": \"$RADIO_TARGET\", \"mode\": \"T\"}" | tee $LOG/out.json; echo
ok "the hub has 999999" wait_for 15 hub_has 999999
ok "not as an app" no grep -q "App call to 999998 from 999999" $LOG/hub-b.log
stop_node
start_node /tmp/e2e/run-slinks.sh
ok "dialed again after a restart" wait_for 15 hub_has 999999
post links-change '{"action": "remove", "node": "999998"}' > /dev/null
ok "removed" wait_for 10 no hub_has 999999

kill $B_PID $STUB_PID 2>/dev/null
finish
