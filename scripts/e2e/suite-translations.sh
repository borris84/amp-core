#!/bin/bash
# The parrot speaks to callers in their language: the summary file's translation
# (parrot-summary.fr.json next to parrot-summary.json, here made by the parrot's
# translate-summary.py with a stand-in translator that puts "FR:" in front of each
# phrase), sent to ElevenLabs (a stand-in) with language_code. English callers keep
# their accent tag and the level sound files; a language without a whole translation,
# or that ElevenLabs doesn't speak, is English. When ElevenLabs fails, Piper says the
# English instead. A model that refuses language_code gets the text without it.
#   1001 F6ABC (French), 1002 VK2ABC (Australian English), 1003 HS1ABC (Thai: English)
. /e2e/common.sh
export AMP_IAX_PORT=4570 AMP_HTTP_PORT=0 AMP_PARROT_SESSION_LIMIT_SEC=0
SOCK=/tmp/e2e/tr.sock
RX="$W/bin/amp-rx -s $SOCK"
CALLERS=$W/bin/stream-callers-test
D=/tmp/e2e/translations
rm -rf $D; mkdir -p $D
cat > $D/astdb.txt <<'X'
1001|F6ABC|France|Paris
1002|VK2ABC|Australia|Sydney
1003|HS1ABC|Thailand|Bangkok
X
cat > $D/cty.dat <<'X'
France:                   14:  27:  EU:   46.00:    -2.00:    -1.0:  F:
    F,HW,HX,HY,TH,TM,TO,TP,TQ,TV,TX;
Australia:                30:  59:  OC:  -23.70:  -132.33:   -10.0:  VK:
    AX,VI,VJ,VK,VL;
Thailand:                 26:  49:  AS:   12.60:   -99.70:    -7.0:  HS:
    E2,HS;
X
cp /parrot/etc/parrot-languages.json $D/languages.json
# The English summary: a level sound, the recording, the numbers
cat > $D/parrot-summary.json <<'X'
{ "summary": "{level_audio} {audio} {measurements}",
  "blocks": { "greeting.ready": "Go ahead." } }
X
# A level sound for every level (0.3 s of 1 kHz)
python3 - $D/levels <<'PY'
import math, os, struct, sys
for n in range(7):
    d = os.path.join(sys.argv[1], str(n)); os.makedirs(d, exist_ok=True)
    with open(os.path.join(d, "beep.s48"), "wb") as f:
        f.write(b"".join(struct.pack("<h", int(3000 * math.sin(2 * math.pi * 1000 * i / 48000))) for i in range(14400)))
PY
EL=/tmp/e2e/elevenlabs-tr.log
rm -f $EL
python3 /e2e/elevenlabs-stub.py 8099 $EL &
STUB_PID=$!
sleep 0.5
ENV="AMP_CONTROL_SOCKET=$SOCK AMP_PARROT_LANGUAGES_FILE=$D/languages.json AMP_ASTDB_FILE=$D/astdb.txt
    AMP_ASTDB_URL=OFF AMP_CTY_FILE=$D/cty.dat AMP_CTY_URL=OFF AMP_PARROT_SUMMARY_FILE=$D/parrot-summary.json
    AMP_PARROT_LEVEL_AUDIO_DIR=$D/levels AMP_TTS_ENGINE=ELEVENLABS AMP_ELEVENLABS_API_KEY=testkey
    AMP_ELEVENLABS_URL=http://127.0.0.1:8099"
# The three callers: quiet, then 3 s of tone, then quiet until the end
call() {  # log name, seconds
    STREAM_CALLERS_ALLOW_END=1 STREAM_CALLERS_SCRIPT="0:1:talk=off,0:2:talk=off,0:3:talk=off,10:1:talk=on,10:2:talk=on,10:3:talk=on,13:1:talk=off,13:2:talk=off,13:3:talk=off" \
        $CALLERS 127.0.0.1:4570/999999 ${2:-26} 500,700,900 0.2 > $LOG/$1.log 2>&1
}
# The stand-in's requests as JSON lines, from line $1 on
requests() { tail -n +$1 $EL | grep '"voice"'; }
ok() { echo "  ok   $1"; }
bad() { echo "  FAIL $1"; fail; }

echo "==== translate-summary.py (a stand-in for Claude)"
python3 /parrot/scripts/test-translate-summary.py | sed 's/^/  /'
[ ${PIPESTATUS[0]} -eq 0 ] || fail

echo "==== The translation"
start_node $PARROT $ENV AMP_ELEVENLABS_VOICE_ID=V1
$RX "summary json" > $D/english.json
python3 -c "import json,sys; d=json.load(open('$D/english.json')); sys.exit(0 if 'value.codec.opus' in d['blocks'] and d['blocks']['greeting.ready'] == 'Go ahead.' else 1)" \
    && ok "summary json: everything, the file and the built-in wording" || bad "summary json"
python3 - $D <<'PY'
import importlib.util, json, sys
d = sys.argv[1]
spec = importlib.util.spec_from_file_location("ts", "/parrot/scripts/translate-summary.py")
ts = importlib.util.module_from_spec(spec); spec.loader.exec_module(ts)
source = json.load(open(d + "/english.json"))
fake = lambda items, lang: {i["id"]: lang.upper() + ":" + i["text"] for i in items}
for lang in ("fr", "de"):
    doc, n = ts.translate_doc(source, None, lang, fake)
    if lang == "de":    # not whole: two blocks missing
        del doc["blocks"]["greeting.ready"], doc["blocks"]["value.hz"]
    json.dump(doc, open("%s/parrot-summary.%s.json" % (d, lang), "w"), ensure_ascii=False, indent=2)
    print("  %s: %d phrases" % (lang, n))
PY
$RX "summary translations" | sed 's/^/  /'
$RX "summary translations" | grep -q "^fr: whole" && $RX "summary translations" | grep -q "^de: 2 missing: greeting.ready value.hz" \
    && ok "fr is whole, de isn't" || bad "summary translations"

echo "==== French, Australian English, Thai (English)"
N=$(($(wc -l < $EL) + 1))
call callers
grep -E "Caller language|Parrot summary \(|Level [0-9] sound:" $LOG/node.log | cut -c1-150 | sed 's/^/  log: /'
requests $N > $D/run1.json
python3 - $D/run1.json <<'PY' || fail
import json, sys
r = [json.loads(l) for l in open(sys.argv[1])]
fr = [x for x in r if x.get("language_code") == "fr"]
au = [x for x in r if x["text"].startswith("[Australian accent] ")]
plain = [x for x in r if "language_code" not in x and not x["text"].startswith("[")]
def ok(c, what):
    print(("  ok   " if c else "  FAIL ") + what)
    return c
good = True
# (asked for a sentence or clause at a time: a piece after the first of a translated
# phrase, ex "Stand by.", doesn't start with the stand-in's "FR:")
good &= ok(len([x for x in fr if x["text"].startswith("FR:")]) >= 3,
    "French: %d requests with language_code fr, the French text (%s)" % (len(fr), [x["text"][:40] for x in fr]))
good &= ok(any("FR:Parrot connected" in x["text"] for x in fr), "the first words of the greeting are French too")
good &= ok(any("FR:Peak is FR:minus" in x["text"] for x in fr), "the numbers' words are from the translation (%s)" %
    [x["text"] for x in fr if "Peak" in x["text"]])
good &= ok(len(au) >= 3 and all("language_code" not in x for x in au), "Australian: %d requests, the tag in front, no language_code" % len(au))
good &= ok(any(x["text"].startswith("[Australian accent] ") and x["text"].endswith(" Go ahead.") for x in au),
    "the English summary file's words")
good &= ok(len(plain) >= 3 and not any(x.get("language_code") == "th" for x in r), "Thai: English (%d requests)" % len(plain))
sys.exit(0 if good else 1)
PY
grep -qF "Caller language: 1003 gets en (ElevenLabs (eleven_v4_turbo) doesn't speak th)" $LOG/node.log \
    && ok "Thai is logged as English" || bad "Thai not logged"
L=$(grep -c "Level [0-9] sound:" $LOG/node.log)
[ "$L" = 2 ] && ok "the level sound files: the two English callers ($L)" || bad "level sound files: $L (want 2)"
grep -q 'TTS request (fr): "FR:' $LOG/node.log && grep -q 'TTS request (en \[Australian accent\]): "' $LOG/node.log \
    && ok "logged with their language" || bad "the TTS requests' language isn't logged"

echo "==== A translation that isn't whole: English"
python3 - $D/languages.json <<'PY'
import json, sys
p = sys.argv[1]; t = json.load(open(p)); t["nodes"]["1001"] = "de"; json.dump(t, open(p, "w"), indent=2)
PY
touch -d "+5 seconds" $D/languages.json
N=$(($(wc -l < $EL) + 1))
call callers-de 16
grep -E "Caller language: (1001|no de)|Parrot summary \(de\)" $LOG/node.log | cut -c1-150 | sed 's/^/  log: /'
grep -qF "Parrot summary (de): parrot-summary.de.json doesn't have greeting.ready, value.hz" $LOG/node.log \
    && grep -qF "Parrot summary (de): callers who speak it get English" $LOG/node.log \
    && grep -q "Caller language: no de summary, so English" $LOG/node.log \
    && ok "logged" || bad "not logged"
requests $N | grep -q '"language_code": "de"' && bad "German was sent" || ok "nothing in German"
# (English, without a tag or a language: 1003 in the first run, and now 1001 and 1003;
# ElevenLabs had it already, so it's the parrot's log that shows it)
C=$(grep -c 'TTS request: "Parrot connected. Stand by."' $LOG/node.log)
[ "$C" = 3 ] && ok "English instead" || bad "English instead: $C (want 3)"

echo "==== ElevenLabs fails: Piper says the English"
python3 - $D/languages.json <<'PY'
import json, sys
p = sys.argv[1]; t = json.load(open(p)); t["nodes"] = {}; json.dump(t, open(p, "w"), indent=2)
PY
touch -d "+10 seconds" $D/languages.json
start_node $PARROT $ENV AMP_ELEVENLABS_VOICE_ID=FAILVOICE
call callers-fail
grep -E 'TTS request \(fr\)|TTS in English instead' $LOG/node.log | head -4 | cut -c1-150 | sed 's/^/  log: /'
grep -q 'TTS in English instead: "Parrot connected. Stand by."' $LOG/node.log && ok "the greeting in English" || bad "no English greeting"
grep -q 'TTS in English instead: ".*Peak is minus' $LOG/node.log && ok "the summary in English" || bad "no English summary"
grep -q "TTS: nothing to say in English instead" $LOG/node.log && bad "a piece without English" || ok "every piece had its English"

echo "==== A model that refuses language_code: the French text without it"
start_node $PARROT $ENV AMP_ELEVENLABS_VOICE_ID=V1 AMP_ELEVENLABS_MODEL=no_lang_model
N=$(($(wc -l < $EL) + 1))
call callers-nolang 8
grep -q "ElevenLabs: no_lang_model doesn't take a language_code: the text goes without it" $LOG/node.log \
    && ok "logged" || bad "not logged"
requests $N | grep '"language_code"' | head -1 | grep -q 'FR:' && ok "asked with it once" || bad "not asked with it"
requests $N | grep -v '"language_code"' | grep -q '"text": "FR:' && ok "then without it, in French" || bad "no French without it"
[ $(requests $N | grep -c '"language_code"') = 1 ] && ok "not asked with it again" || bad "asked with it again"
finish
