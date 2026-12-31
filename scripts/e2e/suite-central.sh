#!/bin/bash
# amp-central: two hubs dial out to the central server over wss:// (a test CA), the
# page's API is driven by users with each role, and the hubs and the server restart.
. /e2e/common.sh
export AMP_HTTP_PORT=0 AMP_NET_TEST_BIND_ADDR4=0.0.0.0
D=/tmp/e2e/central
CENTRAL="python3 -m amp_central -c $D/central.toml"
CHECK="python3 /e2e/central-check.py https://127.0.0.1:8443 $D/ca.pem"
CALLERS=$W/bin/stream-callers-test
mkdir -p $D
cd /central

echo "==== Unit tests"
python3 -m unittest discover tests 2>&1 | tail -3
python3 -m unittest discover tests > /dev/null 2>&1 || fail

echo "==== Set up: a test CA, users, hubs"
openssl req -x509 -newkey rsa:2048 -nodes -days 2 -subj "/CN=Test CA" -keyout $D/ca.key -out $D/ca.pem \
    -addext "basicConstraints=critical,CA:TRUE" -addext "keyUsage=critical,keyCertSign,cRLSign" 2>/dev/null
openssl req -newkey rsa:2048 -nodes -subj "/CN=127.0.0.1" -keyout $D/key.pem -out $D/csr.pem 2>/dev/null
openssl x509 -req -in $D/csr.pem -CA $D/ca.pem -CAkey $D/ca.key -CAcreateserial -days 2 -out $D/cert.pem \
    -extfile <(printf "subjectAltName=IP:127.0.0.1\nkeyUsage=critical,digitalSignature,keyEncipherment\nextendedKeyUsage=serverAuth\nsubjectKeyIdentifier=hash\nauthorityKeyIdentifier=keyid,issuer\n") 2>/dev/null
cat > $D/central.toml <<TOML
listen = "127.0.0.1:8443"
data_dir = "$D/data"
astdb_url = ""
tls_cert = "$D/cert.pem"
tls_key = "$D/key.pem"
TOML
echo admin-pass-1 | $CENTRAL useradd admin --role admin
echo net-pass-12 | $CENTRAL useradd net --role operator
echo look-pass-1 | $CENTRAL useradd look
echo short | $CENTRAL useradd tiny 2>&1 | sed 's/^/  (expected) /'
TA=$($CENTRAL hubadd 999999 --name "Hub A" | sed -n 's/^AMP_CENTRAL_TOKEN=//p')
TB=$($CENTRAL hubadd 999998 --name "Hub B" | sed -n 's/^AMP_CENTRAL_TOKEN=//p')
[ -n "$TA" ] && [ -n "$TB" ] && echo "  ok   hub tokens" || { echo "  FAIL"; fail; }
$CENTRAL users
ls -l $D/data/central.db | awk '{print "  db:", $1}'

C_PID=""
start_central() { $CENTRAL serve >> $LOG/central.log 2>&1 & C_PID=$!; sleep 1.5; }
stop_central() { [ -n "$C_PID" ] && kill $C_PID 2>/dev/null; wait $C_PID 2>/dev/null; C_PID=""; }
cat > /tmp/e2e/la-lists.json <<JSON
{"allowlist": {"1001": "seed", "1002": "seed"}}
JSON
rm -rf /tmp/e2e/central-arch; mkdir -p /tmp/e2e/central-arch
# A big recording (1 MB of audio) to download in parts
python3 -c "
import struct
body = bytes(1000000)
open('/tmp/e2e/central-arch/2020-01-01-00-00-00-big.wav', 'wb').write(b'RIFF' + struct.pack('<I', 36 + len(body)) + b'WAVEfmt ' + struct.pack('<IHHIIHH', 16, 1, 1, 8000, 16000, 2, 16) + b'data' + struct.pack('<I', len(body)) + body)"
rm -f /tmp/e2e/central-{denoise,trim,emphasis}.json
HUB_A="AMP_NOISE_CHECK=ON AMP_DENOISE_FILE=/tmp/e2e/central-denoise.json AMP_EMPHASIS_FILE=/tmp/e2e/central-emphasis.json AMP_SQUELCH_TRIM_FILE=/tmp/e2e/central-trim.json AMP_PRIVATE_NODES_FILE=/tmp/e2e/central-private.json AMP_ARCHIVE=ON AMP_ARCHIVE_DIR=/tmp/e2e/central-arch AMP_LISTS_FILE=/tmp/e2e/la-lists.json AMP_NODE_POLICY=allowlist AMP_APP_POLICY=open AMP_IAX_PORT=4570 AMP_CONTROL_SOCKET=/tmp/e2e/a.sock AMP_CENTRAL_URL=wss://127.0.0.1:8443/hub AMP_CENTRAL_TOKEN=$TA AMP_CENTRAL_CA_FILE=$D/ca.pem"
start_central
start_node $HUB $HUB_A
env AMP_IAX_PORT=4571 AMP_NODE0_NUMBER=999998 AMP_CONTROL_SOCKET=/tmp/e2e/b.sock AMP_LINKS_FILE=/tmp/e2e/lb.json \
    AMP_CENTRAL_URL=wss://127.0.0.1:8443/hub AMP_CENTRAL_TOKEN=$TB AMP_CENTRAL_CA_FILE=$D/ca.pem AMP_CENTRAL_WRITE=OFF \
    $HUB > $LOG/hub-b.log 2>&1 &
B_PID=$!
# A hub with the wrong token, and one that doesn't trust the server's certificate
env AMP_IAX_PORT=4572 AMP_NODE0_NUMBER=999997 AMP_CONTROL_SOCKET=/tmp/e2e/c.sock AMP_LINKS_FILE=/tmp/e2e/lc.json \
    AMP_CENTRAL_URL=wss://127.0.0.1:8443/hub AMP_CENTRAL_TOKEN=nope AMP_CENTRAL_CA_FILE=$D/ca.pem \
    $HUB > $LOG/hub-c.log 2>&1 &
C2_PID=$!
env AMP_IAX_PORT=4573 AMP_NODE0_NUMBER=999999 AMP_CONTROL_SOCKET=/tmp/e2e/d.sock AMP_LINKS_FILE=/tmp/e2e/ld.json \
    AMP_CENTRAL_URL=wss://127.0.0.1:8443/hub AMP_CENTRAL_TOKEN=$TA \
    $HUB > $LOG/hub-d.log 2>&1 &
D_PID=$!
sleep 2

# Callers on hub A: 1001 talks from 3 to 9 s, then 4 s of every 10
TALK="0:1:talk=off,0:2:talk=off,3:1:talk=on,9:1:talk=off"
for t in $(seq 20 10 110); do TALK="$TALK,$t:1:talk=on,$((t + 4)):1:talk=off"; done
STREAM_CALLERS_SCRIPT="$TALK" $CALLERS 127.0.0.1:4570/999999 120 500,700 0.2 > $LOG/callers.log 2>&1 &
CP=$!

echo "==== Hubs connect, status is live"
$CHECK online || fail
grep "Central: connected" $LOG/node.log | head -1
grep -q "refused this node" $LOG/hub-c.log && echo "  ok   a wrong token is refused" || { echo "  FAIL"; fail; }
grep -q "Hub refused: node '999997'" $LOG/central.log && echo "  ok   and logged by the server" || { echo "  FAIL"; fail; }
grep -q "can't connect" $LOG/hub-d.log && ! grep -q "Central: connected" $LOG/hub-d.log \
    && echo "  ok   a hub that doesn't trust the certificate doesn't connect" || { echo "  FAIL"; grep Central $LOG/hub-d.log | head -3; fail; }
kill $C2_PID $D_PID 2>/dev/null

echo "==== Actions by role, tags, the audit log"
$CHECK actions || fail

echo "==== Allow/deny lists, the same on every hub"
$CHECK lists || fail

echo "==== What the hub does with its nodes, and what is turned on"
$CHECK settings || fail

echo "==== The page in a browser (headless Chromium)"
rm -rf $W/ui-shots
python3 /e2e/ui-check.py https://127.0.0.1:8443 admin admin-pass-1 $W/ui-shots || fail

echo "==== A read-only hub"
$CHECK readonly || fail

echo "==== The archive: list, on/off, downloads, delete"
$CHECK archive || fail

echo "==== Hub A goes away and comes back"
stop_node
$CHECK offline || fail
$CHECK lists-offline || fail
start_node $HUB $HUB_A
$CHECK online-a || fail
$CHECK lists-back || fail

echo "==== The server restarts: the hubs dial again"
stop_central
sleep 3
start_central
$CHECK online-a || fail
grep -c "Central: connected" $LOG/node.log | sed 's/^/  times hub A connected: /'

kill $CP $B_PID 2>/dev/null
stop_central
finish
