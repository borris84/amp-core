#!/bin/bash
# The language the parrot speaks to a caller in, from their call sign (logged, and
# asked for on the control socket): a node's call sign from AllStarLink's list of
# nodes, its country from the country file (cty.dat's format), the language from
# the table. Nothing is fetched (the URLs are OFF: the files are already there).
# What the speech can say decides what is used: the ElevenLabs model's languages
# (a stand-in server), or English without the accent tags (Piper).
. /e2e/common.sh
export AMP_IAX_PORT=4570 AMP_HTTP_PORT=0 AMP_PARROT_SESSION_LIMIT_SEC=0
SOCK=/tmp/e2e/lang.sock
RX="$W/bin/amp-rx -s $SOCK"
CALLERS=$W/bin/stream-callers-test
D=/tmp/e2e/languages
mkdir -p $D
cat > $D/astdb.txt <<'X'
1001|F6ABC|France|Paris
1002|VE2XYZ|Quebec|Montreal
1003|vk2abc|Australia|Sydney
2000|N2DYI|Parrot|NJ
2001|HS1ABC|Thailand|Bangkok
X
cat > $D/cty.dat <<'X'
United States:            05:  08:  NA:   37.60:    91.87:     5.0:  K:
    AA,AB,AC,AD,AE,AF,AG,AI,AJ,AK,K,N,W;
Canada:                   05:  09:  NA:   44.35:    78.75:     5.0:  VE:
    CF,CG,CJ,CK,VA,VB,VC,VE,VG,VX,VY9,XL,XM,VA2[4],VE2[4];
France:                   14:  27:  EU:   46.00:    -2.00:    -1.0:  F:
    F,HW,HX,HY,TH,TM,TO,TP,TQ,TV,TX;
Australia:                30:  59:  OC:  -23.70:  -132.33:   -10.0:  VK:
    AX,VI,VJ,VK,VL,AX4[55],VI4[55];
Scotland:                 14:  27:  EU:   56.82:     4.18:     0.0:  GM:
    2A,2M,GM,GS,MA,MM,MS;
Thailand:                 26:  49:  AS:   12.60:   -99.70:    -7.0:  HS:
    E2,HS;
X
# The table that the parrot ships
cp /parrot/etc/parrot-languages.json $D/languages.json

EL=/tmp/e2e/elevenlabs-lang.log
rm -f $EL
python3 /e2e/elevenlabs-stub.py 8098 $EL &
STUB_PID=$!
sleep 0.5
LANGENV="AMP_CONTROL_SOCKET=$SOCK AMP_PARROT_LANGUAGES_FILE=$D/languages.json AMP_ASTDB_FILE=$D/astdb.txt
    AMP_ASTDB_URL=OFF AMP_CTY_FILE=$D/cty.dat AMP_CTY_URL=OFF"
ELENV="AMP_TTS_ENGINE=ELEVENLABS AMP_ELEVENLABS_VOICE_ID=V1 AMP_ELEVENLABS_URL=http://127.0.0.1:8098"

echo "==== ElevenLabs (the stand-in: its model speaks en, fr, de, es, it, pt, nl, ja)"
start_node $PARROT $LANGENV $ELENV AMP_ELEVENLABS_API_KEY=testkey

echo "---- what was read"
grep -E "Node list|Country file|Caller languages" $LOG/node.log | cut -c1-140 | sed 's/^/  /'
grep -q "Node list: 5 nodes" $LOG/node.log && grep -q "Country file: 6 countries" $LOG/node.log \
    && grep -q "Caller languages: 346 countries, 20 prefixes" $LOG/node.log \
    && echo "  ok   all three read" || { echo "  FAIL not read"; fail; }
grep -E "not fetched|fetched from" $LOG/node.log && { echo "  FAIL something was fetched"; fail; } || echo "  ok   nothing fetched"
grep "Speech languages" $LOG/node.log | cut -c1-140 | sed 's/^/  /'
grep -q "Speech languages: ElevenLabs (eleven_v4_turbo) speaks 8 (de, en, es, fr, it, ja, nl, pt)" $LOG/node.log \
    && echo "  ok   the model's languages" || { echo "  FAIL the model's languages"; fail; }
grep -q '"get": "/v1/models", "key": "testkey"' $EL && echo "  ok   asked with the key" || { echo "  FAIL not asked"; fail; }

echo "---- the control socket"
# ask <who> <want>
ask() {
    local got=$($RX "language $1")
    [ "$got" = "$2" ] && echo "  ok   $got" || { echo "  FAIL $1: '$got' (want '$2')"; fail; }
}
ask 1001 "1001: F6ABC, France (F): fr, by its country"
ask 1002 "1002: VE2XYZ, Canada (VE): fr [Quebec French accent], by prefix VE2"
ask 1003 "1003: VK2ABC, Australia (VK): en [Australian accent], by its country"
ask 2000 "2000: N2DYI, United States (K): en, by its country"
ask 3000 "3000: no call sign: en, by default"
ask MM0ABC "MM0ABC: Scotland (GM): en [Scottish accent], by its country"
ask VA3ABC "VA3ABC: Canada (VE): en [Canadian accent], by its country"
ask "f/n2dyi" "f/n2dyi: France (F): fr, by its country"
ask 2001 "2001: HS1ABC, Thailand (HS): th, by its country; spoken to in en (ElevenLabs (eleven_v4_turbo) doesn't speak th)"
ask "" "ElevenLabs (eleven_v4_turbo): 8 languages: de, en, es, fr, it, ja, nl, pt"
ask "a b" "Usage: language [<node number or call sign>]"
# The other commands still work
$RX "rpt stats 999999" | grep -q "Selected system state" && echo "  ok   other commands" || { echo "  FAIL other commands"; fail; }
$RX help | grep -q "^language <node or call sign>" && echo "  ok   in help" || { echo "  FAIL not in help"; fail; }

echo "---- the table is read again when it changes"
python3 - $D/languages.json <<'PY'
import json, sys
p = sys.argv[1]; t = json.load(open(p))
t["nodes"]["1003"] = "de"
json.dump(t, open(p, "w"), indent=2)
PY
touch -d "+5 seconds" $D/languages.json
ask 1003 "1003: VK2ABC, Australia (VK): de, by node"

echo "---- callers (logged when the call comes up)"
STREAM_CALLERS_ALLOW_END=1 STREAM_CALLERS_SCRIPT="0:1:talk=off,0:2:talk=off,0:3:talk=off" \
    $CALLERS 127.0.0.1:4570/999999 8 500,700,900 0.2 > $LOG/callers.log 2>&1
grep "Caller language" $LOG/node.log | cut -c1-140 | sed 's/^/  /'
for want in "1001: F6ABC, France (F): fr, by its country" \
            "1002: VE2XYZ, Canada (VE): fr \[Quebec French accent\], by prefix VE2" \
            "1003: VK2ABC, Australia (VK): de, by node"; do
    grep -q "Caller language: $want" $LOG/node.log && echo "  ok   $want" || { echo "  FAIL $want"; fail; }
done

echo "==== Piper: English, without the accent tags"
start_node $PARROT $LANGENV
ask "" "Piper: 1 language: en"
ask 1001 "1001: F6ABC, France (F): fr, by its country; spoken to in en (Piper doesn't speak fr)"
ask 1003 "1003: VK2ABC, Australia (VK): de, by node; spoken to in en (Piper doesn't speak de)"
ask VK3ABC "VK3ABC: Australia (VK): en [Australian accent], by its country; spoken to without the tag"
ask 2000 "2000: N2DYI, United States (K): en, by its country"

echo "==== ElevenLabs refuses the key: English until it answers"
start_node $PARROT $LANGENV $ELENV AMP_ELEVENLABS_API_KEY=wrongkey
grep "Speech languages" $LOG/node.log | cut -c1-140 | sed 's/^/  /'
grep -q "Speech languages: couldn't ask ElevenLabs (eleven_v4_turbo): models: HTTP 401" $LOG/node.log \
    && echo "  ok   logged" || { echo "  FAIL not logged"; fail; }
ask "" "ElevenLabs (eleven_v4_turbo): its languages aren't known yet (everyone gets English)"
ask 1001 "1001: F6ABC, France (F): fr, by its country; spoken to in en (ElevenLabs (eleven_v4_turbo)'s languages aren't known yet)"
ask VK3ABC "VK3ABC: Australia (VK): en [Australian accent], by its country"

echo "==== A site that sends a web page instead (as country-files.com does to some servers)"
# The page twice, then the file; and a saved file that's a web page
cat > $D/fetch-stub.py <<'X'
import sys
from http.server import BaseHTTPRequestHandler, HTTPServer
n = [0]
class H(BaseHTTPRequestHandler):
    def log_message(self, *a): pass
    def do_GET(self):
        n[0] += 1
        if n[0] <= 2:
            body, ct = b"<!DOCTYPE html>\n<html><head><title>Just a moment...</title></head></html>", "text/html; charset=UTF-8"
        else:
            body, ct = open(sys.argv[2], "rb").read(), "text/plain"
        self.send_response(200); self.send_header("Content-Type", ct)
        self.send_header("Content-Length", str(len(body))); self.end_headers(); self.wfile.write(body)
HTTPServer(("127.0.0.1", int(sys.argv[1])), H).serve_forever()
X
python3 $D/fetch-stub.py 8096 $D/cty.dat &
FETCH_PID=$!
printf '<!DOCTYPE html>\n<html><head><title>Just a moment...</title>' > $D/cty-page.dat
cp $D/cty-page.dat $D/cty-fetched.dat
start_node $PARROT $LANGENV AMP_CTY_FILE=$D/cty-fetched.dat AMP_CTY_URL=http://127.0.0.1:8096/cty.dat \
    AMP_FETCH_FIRST_RETRY_SEC=2
sleep 10
grep "Country file" $LOG/node.log | cut -c1-160 | sed 's/^/  log: /'
grep -qF "Country file: $D/cty-fetched.dat isn't a country file (it starts <!DOCTYPE html> <html><head><title>Just a..." $LOG/node.log \
    && echo "  ok   the saved web page is said at the start" || { echo "  FAIL the saved page isn't said"; fail; }
grep -qF "Country file not fetched: not a country file (text/html: <!DOCTYPE html> <html><head><title>Just a...); again in 2 s" $LOG/node.log \
    && grep -qF "Country file not fetched: not a country file (text/html: <!DOCTYPE html> <html><head><title>Just a...); again in 4 s" $LOG/node.log \
    && echo "  ok   what came instead, and again in 2 s, then 4 s" || { echo "  FAIL not said"; fail; }
grep -q "Country file: 6 countries" $LOG/node.log && echo "  ok   then fetched" || { echo "  FAIL not fetched"; fail; }
ask F6ABC "F6ABC: France (F): fr, by its country; spoken to in en (Piper doesn't speak fr)"
kill $FETCH_PID

echo "==== off: nothing is looked up or fetched"
start_node $PARROT AMP_CONTROL_SOCKET=$SOCK
ask 1001 "Caller languages are off (AMP_PARROT_LANGUAGES_FILE)"
STREAM_CALLERS_ALLOW_END=1 STREAM_CALLERS_SCRIPT="0:1:talk=off" \
    $CALLERS 127.0.0.1:4570/999999 5 500 0.2 > $LOG/callers-off.log 2>&1
grep -qE "Caller language|Node list|Country file" $LOG/node.log && { echo "  FAIL looked up"; fail; } || echo "  ok   nothing looked up"
finish
