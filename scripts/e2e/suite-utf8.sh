#!/bin/bash
# Speech text with characters of more than one byte (Thai's are 3) that is longer
# than the old 256-byte TTS buffer. It used to be cut in the middle of a character,
# and the request to ElevenLabs (JSON) threw: the parrot aborted.
#   - a Thai greeting of 326 bytes goes to ElevenLabs whole
#   - one of 1205 bytes is cut to fit (1023), at a character boundary
#   - the parrot is still running, and nothing threw
. /e2e/common.sh
export AMP_IAX_PORT=4570 AMP_HTTP_PORT=0 AMP_PARROT_SESSION_LIMIT_SEC=0
CALLERS=$W/bin/stream-callers-test
D=/tmp/e2e/utf8
mkdir -p $D
EL=$D/elevenlabs.log
rm -f $EL
python3 /e2e/elevenlabs-stub.py 8097 $EL &
STUB_PID=$!
sleep 0.5
python3 - $D/summary.json <<'PY'
import json, sys
k = "ก"   # ก, 3 bytes in UTF-8
json.dump({"blocks": {
    "greeting.connected": ["Parrot " + "เชื่อมต่อ" * 11 + " " + k * 7],
    "greeting": ["Long " + k * 400]
}}, open(sys.argv[1], "w"), ensure_ascii=False)
PY
start_node $PARROT AMP_PARROT_SUMMARY_FILE=$D/summary.json AMP_TTS_ENGINE=ELEVENLABS \
    AMP_ELEVENLABS_VOICE_ID=V1 AMP_ELEVENLABS_URL=http://127.0.0.1:8097 AMP_ELEVENLABS_API_KEY=testkey
STREAM_CALLERS_ALLOW_END=1 STREAM_CALLERS_SCRIPT="0:1:talk=off" \
    $CALLERS 127.0.0.1:4570/999999 12 500 0.2 > $LOG/callers.log 2>&1
sleep 2

kill -0 $NODE_PID 2>/dev/null && echo "  ok   the parrot is still running" || { echo "  FAIL the parrot stopped"; fail; }
grep -qE "terminate called|TTS request failed" $LOG/node.log && { echo "  FAIL"; grep -E "terminate|failed" $LOG/node.log; fail; } \
    || echo "  ok   nothing threw"
grep -q "Speech text too long (1205 bytes): only the first 1023 are said" $LOG/node.log \
    && echo "  ok   the long one is logged as cut" || { echo "  FAIL not logged"; grep "too long" $LOG/node.log; fail; }
python3 - $EL $D/summary.json <<'PY' || fail
import json, sys
texts = [json.loads(l).get("text") or "" for l in open(sys.argv[1]) if '"text"' in l]
blocks = json.load(open(sys.argv[2]))["blocks"]
want_g, want_l = blocks["greeting.connected"][0], blocks["greeting"][0]
ok = True
def check(c, m):
    global ok
    print(("  ok   " if c else "  FAIL ") + m)
    ok = ok and c
g = [t for t in texts if t.startswith("Parrot ")]
check(len(want_g.encode()) > 255 and g and g[0] == want_g,
      "the %d-byte greeting went whole" % len(want_g.encode()))
l = [t for t in texts if t.startswith("Long ")]
check(l and want_l.startswith(l[0]) and len(l[0].encode()) == 1022,
      "the %d-byte one went cut at a character boundary (%s bytes)" % (len(want_l.encode()), len(l[0].encode()) if l else "none"))
sys.exit(0 if ok else 1)
PY
kill $STUB_PID 2>/dev/null
finish
