#!/bin/bash
# Speech (hub): ElevenLabs (a stand-in server) with Piper when it fails, both brought to
# -23 LUFS; and the link announcements, off unless AMP_LINK_ANNOUNCEMENTS=ON.
. /e2e/common.sh
export AMP_HTTP_PORT=0 AMP_NET_TEST_BIND_ADDR4=0.0.0.0
CALLERS=$W/bin/stream-callers-test
EL=/tmp/e2e/elevenlabs.log
mkdir -p /tmp/e2e
rm -f $EL
python3 /e2e/elevenlabs-stub.py 8097 $EL &
STUB_PID=$!
sleep 0.5
ELENV="AMP_TTS_ENGINE=ELEVENLABS AMP_ELEVENLABS_VOICE_ID=V1 AMP_ELEVENLABS_URL=http://127.0.0.1:8097"
greet() {  # port base -> the caller's log
    STREAM_CALLERS_PORT_BASE=$1 STREAM_CALLERS_RX_BUCKET_MS=500 STREAM_CALLERS_ALLOW_END=1 \
        STREAM_CALLERS_SCRIPT="0:1:talk=off" $CALLERS 127.0.0.1:4570/999999 5 440 0.2 > $LOG/greet-$1.log 2>&1
}
level440() {  # caller log -> the loudest 440 Hz it heard
    awk '$1 == "RX" && $3 == 1 {print $4}' $1 | sort -g | tail -1
}

echo "==== ElevenLabs (the stand-in), brought to -23 LUFS"
start_node $HUB AMP_IAX_PORT=4570 $ELENV AMP_ELEVENLABS_API_KEY=testkey AMP_GREETING="Welcome to the test"
grep -oE "Speech from ElevenLabs.*|Speech is brought to.*" $LOG/node.log | sed 's/^/  log: /'
greet 4620
python3 - $EL <<'PY' || fail
import json, sys
r = [json.loads(l) for l in open(sys.argv[1])]
ok = len(r) == 1 and r[0]["voice"] == "V1" and r[0]["query"].get("output_format") == ["pcm_48000"] \
    and r[0]["key"] == "testkey" and r[0]["model_id"] == "eleven_v4_turbo" and r[0]["text"] == "Welcome to the test"
print(("  ok   " if ok else "  FAIL ") + "asked for: %s" % json.dumps(r))
sys.exit(0 if ok else 1)
PY
grep -oE "TTS from ElevenLabs: .*" $LOG/node.log | head -1 | sed 's/^/  log: /'
grep -qE "TTS from ElevenLabs: -4[0-9]\.[0-9] LUFS, \+[0-9.]+ dB to -23\.[0-9] LUFS" $LOG/node.log \
    && echo "  ok   brought up to -23 LUFS" || { echo "  FAIL"; fail; }
L=$(level440 $LOG/greet-4620.log)
awk -v l="$L" 'BEGIN { exit !(l > -30 && l < -15) }' && echo "  ok   the caller hears it ($L dB at 440 Hz)" || { echo "  FAIL ($L)"; fail; }
greet 4640
grep -q "TTS from ElevenLabs (said before)" $LOG/node.log && [ $(wc -l < $EL) = 1 ] \
    && echo "  ok   said again from what was said before (no second request)" || { echo "  FAIL"; cat $EL; fail; }

echo "==== AMP_ELEVENLABS_SPEED: the voice's own settings, with the speed"
rm -f $EL
start_node $HUB AMP_IAX_PORT=4570 $ELENV AMP_ELEVENLABS_API_KEY=testkey AMP_ELEVENLABS_SPEED=1.1 \
    AMP_GREETING="Welcome to the speed test"
grep -oE "Speech from ElevenLabs.*" $LOG/node.log | sed 's/^/  log: /'
grep -q "Speech from ElevenLabs (eleven_v4_turbo, voice V1, speed 1.1)" $LOG/node.log \
    && echo "  ok   logged" || { echo "  FAIL"; fail; }
greet 4650
python3 - $EL <<'PY' || fail
import json, sys
r = [json.loads(l) for l in open(sys.argv[1])]
gets = [x for x in r if "get" in x]
posts = [x for x in r if "get" not in x]
want = {"stability": 0.3, "similarity_boost": 0.8, "style": 0.1, "use_speaker_boost": False, "speed": 1.1}
ok = len(gets) == 1 and gets[0]["get"] == "/v1/voices/V1/settings" and gets[0]["key"] == "testkey" \
    and len(posts) == 1 and posts[0]["voice_settings"] == want
print(("  ok   " if ok else "  FAIL ") + "sent: %s" % json.dumps(r))
sys.exit(0 if ok else 1)
PY
rm -f $EL
start_node $HUB AMP_IAX_PORT=4570 $ELENV AMP_ELEVENLABS_API_KEY=testkey AMP_ELEVENLABS_SPEED=2 \
    AMP_GREETING="Welcome to the speed test"
greet 4650
grep -q "AMP_ELEVENLABS_SPEED=2 isn't from 0.7 to 1.2" $LOG/node.log \
    && python3 -c "import json,sys; r=[json.loads(l) for l in open(sys.argv[1])]; sys.exit(not (len(r)==1 and r[0]['voice_settings'] is None))" $EL \
    && echo "  ok   out of range: logged, and no voice settings sent" || { echo "  FAIL"; cat $EL; fail; }

echo "==== Speech kept on disk (AMP_TTS_CACHE_DIR): paid for once, also after a restart"
CD=/tmp/e2e/tts-cache
rm -rf $CD; rm -f $EL
posts() { python3 -c "import json,sys; print(sum(1 for l in open(sys.argv[1]) if 'get' not in json.loads(l)))" $EL 2>/dev/null || echo 0; }
texts() { python3 -c "import json,sys; [print(json.loads(l)['text']) for l in open(sys.argv[1]) if 'get' not in json.loads(l)]" $EL; }
start_node $HUB AMP_IAX_PORT=4570 $ELENV AMP_ELEVENLABS_API_KEY=testkey AMP_TTS_CACHE_DIR=$CD \
    AMP_GREETING="Welcome to the cache test."
grep -oE "Speech is kept in .*|Speech is asked for .*" $LOG/node.log | sed 's/^/  log: /'
grep -q "Speech is kept in $CD: 0 pieces, 0.0 MB of at most 1024 MB" $LOG/node.log \
    && grep -q "Speech is asked for a sentence or clause at a time" $LOG/node.log \
    && echo "  ok   logged" || { echo "  FAIL"; fail; }
greet 4720
[ "$(posts)" = 1 ] && [ $(ls $CD/*.pcm | wc -l) = 1 ] && echo "  ok   asked for once, kept in a file" \
    || { echo "  FAIL"; ls -la $CD; cat $EL; fail; }
start_node $HUB AMP_IAX_PORT=4570 $ELENV AMP_ELEVENLABS_API_KEY=testkey AMP_TTS_CACHE_DIR=$CD \
    AMP_GREETING="Welcome to the cache test."
grep -q "Speech is kept in $CD: 1 pieces" $LOG/node.log && echo "  ok   found again at the start" || { echo "  FAIL"; fail; }
greet 4730
grep -q "TTS from ElevenLabs (said before)" $LOG/node.log && [ "$(posts)" = 1 ] \
    && echo "  ok   after a restart: from the disk, not asked for again" || { echo "  FAIL"; cat $EL; fail; }
L=$(level440 $LOG/greet-4730.log)
awk -v l="$L" 'BEGIN { exit !(l > -30 && l < -15) }' && echo "  ok   the caller hears it ($L dB at 440 Hz)" || { echo "  FAIL ($L)"; fail; }

echo "==== Sentences and clauses: each asked for once, joined with pauses"
start_node $HUB AMP_IAX_PORT=4570 $ELENV AMP_ELEVENLABS_API_KEY=testkey AMP_TTS_CACHE_DIR=$CD \
    AMP_GREETING="Welcome to the cache test. Peak is minus 8db, Average is minus 23db."
greet 4740
texts | tail -n +2 > /tmp/e2e/sp-texts.txt
printf 'Peak is minus 8db,\nAverage is minus 23db.\n' | diff - /tmp/e2e/sp-texts.txt > /dev/null \
    && grep -q "TTS from ElevenLabs (3 pieces, 1 said before): " $LOG/node.log \
    && echo "  ok   only the two new pieces asked for: $(paste -sd'|' /tmp/e2e/sp-texts.txt)" \
    || { echo "  FAIL"; cat /tmp/e2e/sp-texts.txt; grep "TTS from" $LOG/node.log; fail; }
# 1 s of tone a piece, with 300 + 150 ms between them: 3.45 s of speech in all
grep -oE "TTS silence trimmed.*" $LOG/node.log | tail -1 | sed 's/^/  log: /'
start_node $HUB AMP_IAX_PORT=4570 $ELENV AMP_ELEVENLABS_API_KEY=testkey AMP_TTS_CACHE_DIR=$CD \
    AMP_GREETING="Average is minus 23db. Peak is minus 8db, Welcome to the cache test."
greet 4750
N0=$(posts)
grep -q "TTS from ElevenLabs (said before, 3 pieces)" $LOG/node.log && [ "$N0" = 3 ] \
    && echo "  ok   the same pieces in another order: nothing asked for" || { echo "  FAIL"; grep "TTS from" $LOG/node.log; fail; }

echo "==== AMP_TTS_PIECES=OFF, =SENTENCES; another speed isn't the same speech; CACHE_DIRECTORY from systemd"
start_node $HUB AMP_IAX_PORT=4570 $ELENV AMP_ELEVENLABS_API_KEY=testkey AMP_TTS_CACHE_DIR=$CD AMP_TTS_PIECES=OFF \
    AMP_GREETING="Welcome to the cache test. Peak is minus 8db, Average is minus 23db."
greet 4760
[ "$(texts | tail -1)" = "Welcome to the cache test. Peak is minus 8db, Average is minus 23db." ] \
    && grep -q "Speech is asked for whole" $LOG/node.log && echo "  ok   OFF: the whole text at once" || { echo "  FAIL"; texts | tail -1; fail; }
start_node $HUB AMP_IAX_PORT=4570 $ELENV AMP_ELEVENLABS_API_KEY=testkey AMP_TTS_CACHE_DIR=$CD AMP_TTS_PIECES=SENTENCES \
    AMP_GREETING="Welcome to the cache test. Peak is minus 9db, Average is minus 23db."
greet 4770
[ "$(texts | tail -1)" = "Peak is minus 9db, Average is minus 23db." ] && grep -q "TTS from ElevenLabs (2 pieces, 1 said before)" $LOG/node.log \
    && echo "  ok   SENTENCES: the second sentence whole" || { echo "  FAIL"; texts | tail -2; fail; }
N0=$(posts)
start_node $HUB AMP_IAX_PORT=4570 $ELENV AMP_ELEVENLABS_API_KEY=testkey AMP_ELEVENLABS_SPEED=1.1 CACHE_DIRECTORY=$CD:/elsewhere \
    AMP_GREETING="Welcome to the cache test."
greet 4780
grep -q "Speech is kept in $CD:" $LOG/node.log && [ "$(posts)" = $((N0 + 1)) ] \
    && echo "  ok   CACHE_DIRECTORY used; at speed 1.1 it is asked for again" || { echo "  FAIL"; grep "Speech is kept" $LOG/node.log; fail; }
start_node $HUB AMP_IAX_PORT=4570 $ELENV AMP_ELEVENLABS_API_KEY=testkey AMP_TTS_CACHE_DIR=OFF CACHE_DIRECTORY=$CD \
    AMP_GREETING="Welcome to the cache test."
grep -q "Speech is kept in memory only" $LOG/node.log && echo "  ok   OFF: in memory only" || { echo "  FAIL"; fail; }
rm -f $EL

echo "==== A wrong key: Piper instead, also at -23 LUFS"
start_node $HUB AMP_IAX_PORT=4570 $ELENV AMP_ELEVENLABS_API_KEY=wrong AMP_GREETING="Welcome to the test"
greet 4660
grep -oE "ElevenLabs: HTTP 401.*" $LOG/node.log | head -1 | cut -c1-110 | sed 's/^/  log: /'
grep -q "ElevenLabs: HTTP 401: .*invalid_api_key" $LOG/node.log && echo "  ok   the reason is logged" || { echo "  FAIL"; fail; }
grep -qE "TTS from Piper: -[0-9.]+ LUFS, [-+][0-9.]+ dB to -23\.[0-9] LUFS" $LOG/node.log \
    && echo "  ok   Piper said it, at -23 LUFS" || { echo "  FAIL"; grep "TTS from" $LOG/node.log; fail; }

echo "==== AMP_TTS_LUFS=OFF: as it comes"
start_node $HUB AMP_IAX_PORT=4570 AMP_TTS_LUFS=OFF AMP_GREETING="Welcome to the test"
greet 4680
grep -q "TTS from Piper$" $LOG/node.log && ! grep -q "Speech is brought to" $LOG/node.log \
    && echo "  ok   not changed" || { echo "  FAIL"; grep "TTS from" $LOG/node.log; fail; }

echo "==== Link announcements: off unless AMP_LINK_ANNOUNCEMENTS=ON"
# The caller links 999999 to 999998 (another node of the hub) with *3: whoever gave the
# command would be told "Node 9 9 9 9 9 8 connected."
for setting in "" ON; do
    rm -f /tmp/e2e/sp-links.json
    start_node $HUB AMP_IAX_PORT=4570 AMP_NODE1_NUMBER=999998 AMP_LINKS_FILE=/tmp/e2e/sp-links.json \
        ${setting:+AMP_LINK_ANNOUNCEMENTS=$setting}
    STREAM_CALLERS_PORT_BASE=4700 STREAM_CALLERS_ALLOW_END=1 STREAM_CALLERS_SCRIPT="0:1:talk=off,1:1:dtmf=*3999998" \
        $CALLERS 127.0.0.1:4570/999999 6 440 0.2 > $LOG/dtmf.log 2>&1
    grep -q "Link: dialing 999998" $LOG/node.log || { echo "  FAIL the *3 didn't dial"; fail; }
    if [ -z "$setting" ]; then
        grep -q 'TTS request: "Node 9 9 9 9 9 8 connected."' $LOG/node.log && { echo "  FAIL announced"; fail; } \
            || echo "  ok   not announced (the default)"
    else
        grep -q 'TTS request: "Node 9 9 9 9 9 8 connected."' $LOG/node.log && echo "  ok   announced with ON" \
            || { echo "  FAIL"; grep "TTS request" $LOG/node.log; fail; }
    fi
done
finish
