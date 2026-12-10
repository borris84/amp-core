#!/bin/bash
# The language the parrot speaks to a caller in, from their call sign (logged, and
# asked for on the control socket): a node's call sign from AllStarLink's list of
# nodes, its country from the country file (cty.dat's format), the language from
# the table. Nothing is fetched (the URLs are OFF: the files are already there).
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
X
# The table that the parrot ships
cp /parrot/etc/parrot-languages.json $D/languages.json

start_node $PARROT AMP_CONTROL_SOCKET=$SOCK AMP_PARROT_LANGUAGES_FILE=$D/languages.json \
    AMP_ASTDB_FILE=$D/astdb.txt AMP_ASTDB_URL=OFF AMP_CTY_FILE=$D/cty.dat AMP_CTY_URL=OFF

echo "---- what was read"
grep -E "Node list|Country file|Caller languages" $LOG/node.log | cut -c1-140 | sed 's/^/  /'
grep -q "Node list: 4 nodes" $LOG/node.log && grep -q "Country file: 5 countries" $LOG/node.log \
    && grep -q "Caller languages: 346 countries, 20 prefixes" $LOG/node.log \
    && echo "  ok   all three read" || { echo "  FAIL not read"; fail; }
grep -E "not fetched|fetched from" $LOG/node.log && { echo "  FAIL something was fetched"; fail; } || echo "  ok   nothing fetched"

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
ask "" "Usage: language <node number or call sign>"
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

echo "---- off: nothing is looked up or fetched"
start_node $PARROT AMP_CONTROL_SOCKET=$SOCK
ask 1001 "Caller languages are off (AMP_PARROT_LANGUAGES_FILE)"
STREAM_CALLERS_ALLOW_END=1 STREAM_CALLERS_SCRIPT="0:1:talk=off" \
    $CALLERS 127.0.0.1:4570/999999 5 500 0.2 > $LOG/callers-off.log 2>&1
grep -qE "Caller language|Node list|Country file" $LOG/node.log && { echo "  FAIL looked up"; fail; } || echo "  ok   nothing looked up"
finish
