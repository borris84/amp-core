#include <cstdlib>
#include <iostream>
#include <cassert>
#include <cstring>
#include <cmath>
#include <vector>

#include "IAX2Util.h"
#include "IAX2FrameFull.h"
#include "Transcoder_G722.h"
#include "Transcoder_Opus.h"

using namespace std;
using namespace kc1fsz;

static void testPrefLetters() {

    // These values come from Asterisk's iax2_supported_formats[] table
    // (channels/iax2/codec_pref.c). The letter is NOT the bit position.
    assert(codecLetterToMask('C') == CODECType::IAX2_CODEC_GSM_FULL);
    assert(codecLetterToMask('D') == CODECType::IAX2_CODEC_G711_ULAW);
    assert(codecLetterToMask('E') == CODECType::IAX2_CODEC_G711_ALAW);
    assert(codecLetterToMask('H') == CODECType::IAX2_CODEC_SLIN_8K);
    assert(codecLetterToMask('M') == 0x00000400); // ILBC
    assert(codecLetterToMask('N') == CODECType::IAX2_CODEC_G726_AAL2);
    assert(codecLetterToMask('O') == CODECType::IAX2_CODEC_G722);
    assert(codecLetterToMask('P') == CODECType::IAX2_CODEC_SLIN_16K);
    // CODECs above bit 31
    assert(codecLetterToMask('L') == 0x0000000200000000ULL); // SPEEX16
    assert(codecLetterToMask(']') == 0x0000000100000000ULL); // G719
    assert(codecLetterToMask('f') == CODECType::IAX2_CODEC_OPUS);
    // Video/text/reserved/placeholder slots are not CODECs
    assert(codecLetterToMask('Q') == 0); // JPEG
    assert(codecLetterToMask('Y') == 0); // T140
    assert(codecLetterToMask('\\') == 0); // reserved
    assert(codecLetterToMask('e') == 0); // placeholder
    assert(codecLetterToMask('g') == 0); // VP8
    assert(codecLetterToMask('A') == 0);
    assert(codecLetterToMask('z') == 0);

    assert(codecMaskToLetter(CODECType::IAX2_CODEC_G711_ULAW) == 'D');
    assert(codecMaskToLetter(CODECType::IAX2_CODEC_SLIN_8K) == 'H');
    assert(codecMaskToLetter(CODECType::IAX2_CODEC_SLIN_16K) == 'P');
    assert(codecMaskToLetter(CODECType::IAX2_CODEC_G726_AAL2) == 'N');
    assert(codecMaskToLetter(CODECType::IAX2_CODEC_G722) == 'O');
    assert(codecMaskToLetter(CODECType::IAX2_CODEC_OPUS) == 'f');
    // Not representable
    assert(codecMaskToLetter(CODECType::IAX2_CODEC_SLIN_48K) == 0);
    assert(codecMaskToLetter(0) == 0);

    uint64_t result[3];
    assert(parseCodecPref("EDH", result, 3) == 3);
    assert(result[0] == CODECType::IAX2_CODEC_G711_ALAW);
    assert(result[1] == CODECType::IAX2_CODEC_G711_ULAW);
    assert(result[2] == CODECType::IAX2_CODEC_SLIN_8K);

    // Pre-2026-11 Ampersand nodes sent "QDF" meaning SLIN16, ULAW, G726_AAL2
    uint64_t legacy[3];
    assert(parseCodecPref("QDF", legacy, 3, true) == 3);
    assert(legacy[0] == CODECType::IAX2_CODEC_SLIN_16K);
    assert(legacy[1] == CODECType::IAX2_CODEC_G711_ULAW);
    assert(legacy[2] == CODECType::IAX2_CODEC_G726_AAL2);
    // ... which Asterisk would interpret as (nothing), ULAW, G726 
    assert(parseCodecPref("QDF", legacy, 3) == 2);

    // Legacy detection: the old 64-bit encoding of the 32-bit value
    const uint32_t legacyNarrow = 0x804c;
    const uint32_t legacyWide = 0x08000000 | 0x400 | 0x100 | 0x4;
    assert(isLegacyAmpersandWideCodec(legacyNarrow, legacyWide));
    assert(!isLegacyAmpersandWideCodec(legacyNarrow, legacyNarrow));

    // A typical ASL3 preference list: ulaw, adpcm, gsm, slin16
    uint64_t r2[8];
    assert(parseCodecPref("DGCP", r2, 8) == 4);
    assert(r2[3] == CODECType::IAX2_CODEC_SLIN_16K);

    // A list with OPUS first and a video format that gets dropped
    uint64_t r3[8];
    assert(parseCodecPref("fQDP", r3, 8) == 3);
    assert(r3[0] == CODECType::IAX2_CODEC_OPUS);
    assert(r3[1] == CODECType::IAX2_CODEC_G711_ULAW);
    assert(r3[2] == CODECType::IAX2_CODEC_SLIN_16K);

    // The legacy mapping is 32-bit only, so 'f' means nothing there
    // ('B' + 36 is past bit 31)
    assert(parseCodecPref("f", r3, 8, true) == 0);
}

static void testWide() {
    // The 9-byte format is version 0 + 64-bit network byte order
    char buf[9];
    fillCodecWide(CODECType::IAX2_CODEC_SLIN_16K, buf);
    const uint8_t expSlin16[9] = { 0, 0, 0, 0, 0, 0, 0, 0x80, 0x00 };
    assert(memcmp(buf, expSlin16, 9) == 0);

    fillCodecWide(CODECType::IAX2_CODEC_SLIN_8K, buf);
    const uint8_t expSlin8[9] = { 0, 0, 0, 0, 0, 0, 0, 0x00, 0x40 };
    assert(memcmp(buf, expSlin8, 9) == 0);

    fillCodecWide(CODECType::IAX2_CODEC_G722, buf);
    const uint8_t expG722[9] = { 0, 0, 0, 0, 0, 0, 0, 0x10, 0x00 };
    assert(memcmp(buf, expG722, 9) == 0);

    // OPUS is bit 34, which lands in the 4th byte of the bitfield
    fillCodecWide(CODECType::IAX2_CODEC_OPUS, buf);
    const uint8_t expOpus[9] = { 0, 0, 0, 0, 0x04, 0, 0, 0, 0 };
    assert(memcmp(buf, expOpus, 9) == 0);

    // Top and bottom bits make it through
    fillCodecWide(0x8000000000000001ULL, buf);
    const uint8_t expEnds[9] = { 0, 0x80, 0, 0, 0, 0, 0, 0, 0x01 };
    assert(memcmp(buf, expEnds, 9) == 0);

    const uint64_t all = CODECType::IAX2_CODEC_G711_ULAW | CODECType::IAX2_CODEC_SLIN_8K |
        CODECType::IAX2_CODEC_SLIN_16K | CODECType::IAX2_CODEC_G726_AAL2 |
        CODECType::IAX2_CODEC_G722 | CODECType::IAX2_CODEC_OPUS;
    fillCodecWide(all, buf);
    uint64_t back = 0;
    assert(parseCodecWide((const uint8_t*)buf, 9, &back));
    assert(back == all);

    // What Asterisk sends for an OPUS + ULAW capability
    const uint8_t asteriskOpusUlaw[9] = { 0, 0, 0, 0, 0x04, 0, 0, 0, 0x04 };
    assert(parseCodecWide(asteriskOpusUlaw, 9, &back));
    assert(back == (CODECType::IAX2_CODEC_OPUS | CODECType::IAX2_CODEC_G711_ULAW));

    // Wrong version/length
    uint8_t bad[9] = { 1, 0, 0, 0, 0, 0, 0, 0, 4 };
    assert(!parseCodecWide(bad, 9, &back));
    assert(!parseCodecWide(bad, 8, &back));
}

static void testSubclass() {
    assert(compressCodecSubclass(CODECType::IAX2_CODEC_G711_ULAW) == 0x04);
    assert(compressCodecSubclass(CODECType::IAX2_CODEC_SLIN_8K) == 0x40);
    assert(compressCodecSubclass(CODECType::IAX2_CODEC_G722) == 0x8c);
    assert(compressCodecSubclass(CODECType::IAX2_CODEC_SLIN_16K) == 0x8f);
    assert(uncompressCodecSubclass(0x8f) == CODECType::IAX2_CODEC_SLIN_16K);
    assert(uncompressCodecSubclass(0x8c) == CODECType::IAX2_CODEC_G722);
    assert(uncompressCodecSubclass(0x04) == CODECType::IAX2_CODEC_G711_ULAW);
    // OPUS is bit 34: 0x80 | 34
    assert(compressCodecSubclass(CODECType::IAX2_CODEC_OPUS) == 0xa2);
    assert(uncompressCodecSubclass(0xa2) == CODECType::IAX2_CODEC_OPUS);
    // Highest representable bit
    assert(compressCodecSubclass(0x8000000000000000ULL) == 0xbf);
    assert(uncompressCodecSubclass(0xbf) == 0x8000000000000000ULL);
    // Asterisk's "compressed -1"
    assert(uncompressCodecSubclass(0xff) == 0);
}

static void testResolveIEs() {
    uint64_t c = 0;
    bool legacy = true;

    // Asterisk/ASL3: both present and agree (no bits above 31)
    assert(resolveCodecIEs(true, 0x8004, true, 0x8004, &c, &legacy));
    assert(c == 0x8004 && !legacy);

    // Asterisk/rpt_advanced offering OPUS + ULAW: the 32-bit IE only has 
    // ULAW, the 64-bit IE adds OPUS. The 64-bit version must win.
    const uint64_t opusUlaw = CODECType::IAX2_CODEC_OPUS | CODECType::IAX2_CODEC_G711_ULAW;
    assert(resolveCodecIEs(true, 0x4, true, opusUlaw, &c, &legacy));
    assert(c == opusUlaw && !legacy);

    // FORMAT for an OPUS-only call: 32-bit IE is 0 (truncated)
    assert(resolveCodecIEs(true, 0, true, CODECType::IAX2_CODEC_OPUS, &c, &legacy));
    assert(c == CODECType::IAX2_CODEC_OPUS && !legacy);

    // Pre-2026-11 Ampersand: the 64-bit IE disagrees, use the 32-bit IE.
    // (This is the legacy encoding of ULAW|SLIN8|SLIN16|G726_AAL2.)
    const uint32_t legacyNarrow = 0x804c;
    const uint64_t legacyWide = 0x08000000 | 0x400 | 0x100 | 0x4;
    assert(resolveCodecIEs(true, legacyNarrow, true, legacyWide, &c, &legacy));
    assert(c == legacyNarrow && legacy);

    // Pre-2026-11 Ampersand ulaw-only happens to encode identically. That 
    // encoding never sets the upper 32 bits so the result is still right.
    assert(resolveCodecIEs(true, 0x4, true, 0x4, &c, &legacy));
    assert(c == 0x4 && !legacy);

    // Only one present
    assert(resolveCodecIEs(true, 0x40, false, 0, &c, &legacy));
    assert(c == 0x40 && !legacy);
    assert(resolveCodecIEs(false, 0, true, opusUlaw, &c, &legacy));
    assert(c == opusUlaw && !legacy);

    // Neither
    assert(!resolveCodecIEs(false, 0, false, 0, &c, &legacy));

    // legacyAmpersand is optional
    assert(resolveCodecIEs(true, legacyNarrow, true, legacyWide, &c));
    assert(c == legacyNarrow);
}

static void testPrefsAndOptional() {
    const uint64_t BASE_LOW32 = CODECType::IAX2_CODEC_G711_ULAW | 
        CODECType::IAX2_CODEC_SLIN_8K | CODECType::IAX2_CODEC_SLIN_16K | 
        CODECType::IAX2_CODEC_G726_AAL2;
    char p[16];
    // G.722 is optional and off by default
    assert(!isCodecSupported(CODECType::IAX2_CODEC_G722));
    makeCodecPrefString(p, sizeof(p));
    assert(strcmp(p, "PHDN") == 0);

    setCodecEnabled(CODECType::IAX2_CODEC_G722, true);
    assert(isCodecSupported(CODECType::IAX2_CODEC_G722));
    makeCodecPrefString(p, sizeof(p));
    assert(strcmp(p, "POHDN") == 0);

    // A caller that only does G.722 + ulaw and asks for G.722
    uint64_t ours[8];
    unsigned oursLen = getCodecPrefs(ours, 8);
    assert(assignCodec(CODECType::IAX2_CODEC_G722 | CODECType::IAX2_CODEC_G711_ULAW,
        CODECType::IAX2_CODEC_G722, 0, 0, getSupportedCodecs(), ours, oursLen) ==
        CODECType::IAX2_CODEC_G722);

    // Base CODECs can't be turned off
    setCodecEnabled(CODECType::IAX2_CODEC_G711_ULAW, false);
    assert(isCodecSupported(CODECType::IAX2_CODEC_G711_ULAW));

    setCodecEnabled(CODECType::IAX2_CODEC_G722, false);
    assert(!isCodecSupported(CODECType::IAX2_CODEC_G722));

    // Opus is optional and off by default
    assert(!isCodecSupported(CODECType::IAX2_CODEC_OPUS));
    assert((getSupportedCodecs() >> 32) == 0);

    setCodecEnabled(CODECType::IAX2_CODEC_OPUS, true);
    assert(isCodecSupported(CODECType::IAX2_CODEC_OPUS));
    assert(getSupportedCodecs() & CODECType::IAX2_CODEC_OPUS);
    makeCodecPrefString(p, sizeof(p));
    // Ahead of SLIN16
    assert(strcmp(p, "fPHDN") == 0);

    // Both optional CODECs on
    setCodecEnabled(CODECType::IAX2_CODEC_G722, true);
    makeCodecPrefString(p, sizeof(p));
    assert(strcmp(p, "fPOHDN") == 0);
    setCodecEnabled(CODECType::IAX2_CODEC_G722, false);

    // The capability goes out in the wide IE only; the narrow one is the
    // low 32 bits, so an old peer never sees the Opus bit
    char wide[9];
    fillCodecWide(getSupportedCodecs(), wide);
    uint64_t back = 0;
    assert(parseCodecWide((const uint8_t*)wide, 9, &back));
    assert(back == getSupportedCodecs());
    assert(((uint32_t)(back & 0xffffffffULL)) == (uint32_t)BASE_LOW32);

    oursLen = getCodecPrefs(ours, 8);
    // rpt_advanced style: ulaw desired, Opus capable. Caller's desire wins.
    assert(assignCodec(CODECType::IAX2_CODEC_OPUS | CODECType::IAX2_CODEC_G711_ULAW,
        CODECType::IAX2_CODEC_G711_ULAW, 0, 0, getSupportedCodecs(), ours, oursLen) ==
        CODECType::IAX2_CODEC_G711_ULAW);
    // Asks for Opus
    assert(assignCodec(CODECType::IAX2_CODEC_OPUS | CODECType::IAX2_CODEC_G711_ULAW,
        CODECType::IAX2_CODEC_OPUS, 0, 0, getSupportedCodecs(), ours, oursLen) ==
        CODECType::IAX2_CODEC_OPUS);
    // No desire/prefs: our preference puts Opus ahead of the 8K CODECs
    assert(assignCodec(CODECType::IAX2_CODEC_OPUS | CODECType::IAX2_CODEC_G711_ULAW,
        0, 0, 0, getSupportedCodecs(), ours, oursLen) ==
        CODECType::IAX2_CODEC_OPUS);
    // ... and of 16K linear
    assert(assignCodec(CODECType::IAX2_CODEC_OPUS | CODECType::IAX2_CODEC_SLIN_16K,
        0, 0, 0, getSupportedCodecs(), ours, oursLen) ==
        CODECType::IAX2_CODEC_OPUS);

    // 48K linear is optional, off by default, and first when on. It has 
    // no CODEC_PREFS letter, so it doesn't appear in the string.
    assert(!isCodecSupported(CODECType::IAX2_CODEC_SLIN_48K));
    setCodecEnabled(CODECType::IAX2_CODEC_SLIN_48K, true);
    assert(isCodecSupported(CODECType::IAX2_CODEC_SLIN_48K));
    oursLen = getCodecPrefs(ours, 8);
    assert(oursLen == 6);
    assert(ours[0] == CODECType::IAX2_CODEC_SLIN_48K);
    assert(ours[1] == CODECType::IAX2_CODEC_OPUS);
    assert(ours[2] == CODECType::IAX2_CODEC_SLIN_16K);
    makeCodecPrefString(p, sizeof(p));
    assert(strcmp(p, "fPHDN") == 0);
    // It's in the low 32 bits, so the narrow IE carries it too
    assert((uint32_t)(getSupportedCodecs() & 0xffffffffULL) & CODECType::IAX2_CODEC_SLIN_48K);
    // Another Ampersand node with everything: SLIN48 wins
    const uint64_t ampAll = CODECType::IAX2_CODEC_SLIN_48K | CODECType::IAX2_CODEC_OPUS | 
        CODECType::IAX2_CODEC_SLIN_16K | CODECType::IAX2_CODEC_G711_ULAW;
    assert(assignCodec(ampAll, 0, 0, 0, getSupportedCodecs(), ours, oursLen) ==
        CODECType::IAX2_CODEC_SLIN_48K);
    // Asterisk/rpt_advanced never offer it, so Opus is the best they get
    assert(assignCodec(ampAll & ~(uint64_t)CODECType::IAX2_CODEC_SLIN_48K, 0, 0, 0, 
        getSupportedCodecs(), ours, oursLen) == CODECType::IAX2_CODEC_OPUS);
    // Subclass byte for a full voice frame
    assert(compressCodecSubclass(CODECType::IAX2_CODEC_SLIN_48K) == 0x9d);
    assert(uncompressCodecSubclass(0x9d) == CODECType::IAX2_CODEC_SLIN_48K);
    setCodecEnabled(CODECType::IAX2_CODEC_SLIN_48K, false);
    assert(!isCodecSupported(CODECType::IAX2_CODEC_SLIN_48K));

    setCodecEnabled(CODECType::IAX2_CODEC_OPUS, false);
    assert(!isCodecSupported(CODECType::IAX2_CODEC_OPUS));
    assert((getSupportedCodecs() >> 32) == 0);
    makeCodecPrefString(p, sizeof(p));
    assert(strcmp(p, "PHDN") == 0);
    assert(maxVoiceFrameSize(CODECType::IAX2_CODEC_G722) == 160);
    assert(codecBlockSize(CODECType::IAX2_CODEC_G722) == 320);
}

static void testAssignment() {
    // Preference tests.
    // In this test the only place the caller and the callee share a capability
    // is with the G711_ULAW CODEC.
    uint64_t callerPrefs[2];
    callerPrefs[0] = CODECType::IAX2_CODEC_SLIN_8K;
    callerPrefs[1] = CODECType::IAX2_CODEC_G711_ULAW;
    uint64_t callerCapability = CODECType::IAX2_CODEC_SLIN_8K |
        CODECType::IAX2_CODEC_G711_ULAW;

    uint64_t calleePrefs[1];
    calleePrefs[0] = CODECType::IAX2_CODEC_SLIN_16K;
    uint64_t calleeCapability = CODECType::IAX2_CODEC_G711_ULAW |
        CODECType::IAX2_CODEC_SLIN_16K;

    assert(assignCodec(callerCapability, 0, callerPrefs, 2,
        calleeCapability, calleePrefs, 1) == CODECType::IAX2_CODEC_G711_ULAW);

    // 64-bit: a caller that wants OPUS gets it if the callee can do it ...
    const uint64_t opusUlaw = CODECType::IAX2_CODEC_OPUS | CODECType::IAX2_CODEC_G711_ULAW;
    uint64_t opusPrefs[2] = { CODECType::IAX2_CODEC_OPUS, CODECType::IAX2_CODEC_G711_ULAW };
    assert(assignCodec(opusUlaw, CODECType::IAX2_CODEC_OPUS, opusPrefs, 2,
        opusUlaw | CODECType::IAX2_CODEC_SLIN_16K, calleePrefs, 1) == 
        CODECType::IAX2_CODEC_OPUS);
    // ... and falls back to ULAW if it can't
    assert(assignCodec(opusUlaw, CODECType::IAX2_CODEC_OPUS, opusPrefs, 2,
        calleeCapability, calleePrefs, 1) == CODECType::IAX2_CODEC_G711_ULAW);
}

/**
 * Some apps send several CODECs as the one they want (ex: 0x44, ulaw and slin8).
 * A call gets one of them, never the two (no voice frame would match it).
 */
static void testSeveralDesired() {
    const uint64_t ulaw = CODECType::IAX2_CODEC_G711_ULAW, slin8 = CODECType::IAX2_CODEC_SLIN_8K,
        slin16 = CODECType::IAX2_CODEC_SLIN_16K;
    const uint64_t both = ulaw | slin8;
    // By the caller's preferences first
    const uint64_t callerPrefs[] = { ulaw, slin8 };
    const uint64_t calleePrefs[] = { slin16, slin8, ulaw };
    assert(assignCodec(both, both, callerPrefs, 2, ulaw | slin8 | slin16, calleePrefs, 3) == ulaw);
    // Then the callee's
    assert(assignCodec(both, both, 0, 0, ulaw | slin8 | slin16, calleePrefs, 3) == slin8);
    // Neither: the lowest
    assert(assignCodec(both, both, 0, 0, ulaw | slin8 | slin16, 0, 0) == ulaw);
    // Only one of them is had here: that one
    assert(assignCodec(both, both, 0, 0, slin8 | slin16, calleePrefs, 3) == slin8);
    // One CODEC wanted: as before
    assert(assignCodec(both, ulaw, 0, 0, ulaw | slin8, calleePrefs, 3) == ulaw);
    cout << "testSeveralDesired OK" << endl;
}

static void testFrameSizes() {
    // Fixed-size CODECs need an exact match
    const struct { CODECType c; unsigned size; } fixed[] = {
        { CODECType::IAX2_CODEC_G711_ULAW, 160 },
        { CODECType::IAX2_CODEC_G726_AAL2, 80 },
        { CODECType::IAX2_CODEC_SLIN_8K, 320 },
        { CODECType::IAX2_CODEC_G722, 160 },
        { CODECType::IAX2_CODEC_SLIN_16K, 640 },
        { CODECType::IAX2_CODEC_SLIN_48K, 1920 },
    };
    for (const auto& f : fixed) {
        assert(!isVariableFrameSize(f.c));
        assert(maxVoiceFrameSize(f.c) == f.size);
        assert(maxVoiceFrameSize(f.c) <= MAX_VOICE_FRAME_SIZE);
        assert(isValidVoiceFrameSize(f.c, f.size));
        assert(!isValidVoiceFrameSize(f.c, f.size - 1));
        assert(!isValidVoiceFrameSize(f.c, f.size + 1));
        assert(!isValidVoiceFrameSize(f.c, 0));
    }

    // OPUS is variable-size, 1 to 1275 bytes
    const CODECType opus = CODECType::IAX2_CODEC_OPUS;
    assert(isVariableFrameSize(opus));
    assert(maxVoiceFrameSize(opus) == 1275);
    assert(maxVoiceFrameSize(opus) <= MAX_VOICE_FRAME_SIZE);
    assert(!isValidVoiceFrameSize(opus, 0));
    assert(isValidVoiceFrameSize(opus, 1));
    assert(isValidVoiceFrameSize(opus, 80));
    assert(isValidVoiceFrameSize(opus, 1275));
    assert(!isValidVoiceFrameSize(opus, 1276));

    // Unknown/unnegotiable CODECs never have a valid size
    assert(!isValidVoiceFrameSize(CODECType::IAX2_CODEC_UNKNOWN, 0));
    assert(!isValidVoiceFrameSize(CODECType::IAX2_CODEC_UNKNOWN, 160));
    assert(!isValidVoiceFrameSize(CODECType::IAX2_CODEC_PCM_48K, 1920));
    // The largest frame (SLIN_48K) fits in a full frame
    assert(MAX_VOICE_FRAME_SIZE == 1920);
    assert(MAX_VOICE_FRAME_SIZE <= IAX2FrameFull::MAX_BODY_LEN);

    // The default Transcoder::encodeFrame() (fixed-size CODECs) reports 
    // the frame size, or 0 if encode() fails
    Transcoder_G722 tc;
    int16_t pcm[320] = { 0 };
    uint8_t code[MAX_VOICE_FRAME_SIZE];
    assert(tc.encodeFrame(pcm, 320, code, 160) == 160);
    assert(tc.encodeFrame(pcm, 320, code, 10) == 0);
}

static void testAppAuth() {
    char token[65], cs[65];
    const char* sha = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
    char name[100];
    snprintf(name, sizeof(name), "%s/n0call", sha);
    assert(parseAppAuthCallingName(name, token, sizeof(token), cs, sizeof(cs)));
    assert(strcmp(token, sha) == 0);
    assert(strcmp(cs, "N0CALL") == 0);

    // Legacy WebTransceiver: token only
    assert(parseAppAuthCallingName("abcdefABCDEF", token, sizeof(token), cs, sizeof(cs)));
    assert(strcmp(token, "abcdefABCDEF") == 0);
    assert(cs[0] == 0);

    // Legacy tokens come from a password hash and may have punctuation
    assert(parseAppAuthCallingName("a$b.c+d=e1F2", token, sizeof(token), cs, sizeof(cs)));
    assert(strcmp(token, "a$b.c+d=e1F2") == 0);
    assert(cs[0] == 0);

    // Malformed: empty, whitespace, bad callsign, too long
    assert(!parseAppAuthCallingName("", token, sizeof(token), cs, sizeof(cs)));
    assert(!parseAppAuthCallingName("/N0CALL", token, sizeof(token), cs, sizeof(cs)));
    assert(!parseAppAuthCallingName("abc def/N0CALL", token, sizeof(token), cs, sizeof(cs)));
    assert(!parseAppAuthCallingName("abc/N0CALL&x", token, sizeof(token), cs, sizeof(cs)));
    assert(!parseAppAuthCallingName("abc/N0/CALL", token, sizeof(token), cs, sizeof(cs)));
    snprintf(name, sizeof(name), "%sX/N0CALL", sha);
    assert(!parseAppAuthCallingName(name, token, sizeof(token), cs, sizeof(cs)));

    // Responses from the API
    char v[65];
    assert(interpretAppAuthResponse("OHYESN0CALL", "N0CALL", v, sizeof(v)));
    assert(strcmp(v, "N0CALL") == 0);
    assert(interpretAppAuthResponse("OHYESN0CALL\n", "n0call", v, sizeof(v)));
    assert(!interpretAppAuthResponse("OHYESW1AW", "N0CALL", v, sizeof(v)));
    assert(!interpretAppAuthResponse("OHYESN0CALLX", "N0CALL", v, sizeof(v)));
    assert(!interpretAppAuthResponse("", "N0CALL", v, sizeof(v)));
    assert(!interpretAppAuthResponse("?", "N0CALL", v, sizeof(v)));
    assert(!interpretAppAuthResponse("OHYES", "", v, sizeof(v)));
    // Legacy client: we take the API's callsign
    assert(interpretAppAuthResponse("OHYESw1aw", "", v, sizeof(v)));
    assert(strcmp(v, "W1AW") == 0);
}

static void testG722() {
    // Round-trip a 1 kHz tone at 16k through G.722 and make sure that
    // it comes back (after the codec delay) with a reasonable SNR.
    Transcoder_G722 tc;
    const unsigned blocks = 25;
    const unsigned n = 320;
    int16_t in[blocks * n], out[blocks * n];
    for (unsigned i = 0; i < blocks * n; i++)
        in[i] = (int16_t)(8000.0 * sin(2.0 * M_PI * 1000.0 * i / 16000.0));
    for (unsigned b = 0; b < blocks; b++) {
        uint8_t code[160];
        assert(tc.encode(in + b * n, n, code, sizeof(code)));
        assert(tc.decode(code, sizeof(code), out + b * n, n));
    }
    // Find the delay that best lines things up
    double bestSnr = -1000;
    for (unsigned d = 0; d < 64; d++) {
        double sig = 0, err = 0;
        // Skip the first few blocks while the ADPCM adapts
        for (unsigned i = 5 * n; i < blocks * n - d; i++) {
            sig += (double)in[i] * in[i];
            double e = (double)out[i + d] - in[i];
            err += e * e;
        }
        double snr = 10.0 * log10(sig / (err + 1));
        if (snr > bestSnr)
            bestSnr = snr;
    }
    cout << "G.722 round-trip SNR " << bestSnr << " dB" << endl;
    assert(bestSnr > 20.0);

    // Size validation
    uint8_t code[10];
    assert(!tc.encode(in, n, code, sizeof(code)));
}

// Encodes then decodes a tone through Opus. Returns the SNR after lining
// up the codec delay, and the output/input level ratio in dB.
static void opusRoundTrip(Transcoder_Opus& tc, double hz, double* snrDb, 
    double* levelDb, unsigned* maxPacket) {
    const unsigned blocks = 50;
    const unsigned n = Transcoder_Opus::BLOCK_SIZE;
    static int16_t in[blocks * n], out[blocks * n];
    for (unsigned i = 0; i < blocks * n; i++)
        in[i] = (int16_t)(8000.0 * sin(2.0 * M_PI * hz * i / 48000.0));
    *maxPacket = 0;
    for (unsigned b = 0; b < blocks; b++) {
        uint8_t code[MAX_VOICE_FRAME_SIZE];
        unsigned len = tc.encodeFrame(in + b * n, n, code, sizeof(code));
        assert(isValidVoiceFrameSize(CODECType::IAX2_CODEC_OPUS, len));
        if (len > *maxPacket)
            *maxPacket = len;
        assert(tc.decode(code, len, out + b * n, n));
    }
    // Skip the first blocks while the encoder settles
    const unsigned start = 10 * n;
    double bestSnr = -1000, sigIn = 0, sigOut = 0;
    for (unsigned i = start; i < blocks * n - 1000; i++) {
        sigIn += (double)in[i] * in[i];
        sigOut += (double)out[i] * out[i];
    }
    for (unsigned d = 0; d < 1000; d++) {
        double sig = 0, err = 0;
        for (unsigned i = start; i < blocks * n - d; i++) {
            sig += (double)in[i] * in[i];
            double e = (double)out[i + d] - in[i];
            err += e * e;
        }
        double snr = 10.0 * log10(sig / (err + 1));
        if (snr > bestSnr)
            bestSnr = snr;
    }
    *snrDb = bestSnr;
    *levelDb = 10.0 * log10((sigOut + 1) / (sigIn + 1));
}

// A voice-like signal at 48K: harmonics of a gliding pitch with formant-ish 
// rolloff and syllable-rate amplitude modulation. (Opus only puts FEC data 
// in speech-like packets; a steady tone doesn't get any.)
static vector<int16_t> makeVoice(double f0, unsigned samples) {
    vector<int16_t> x(samples);
    double ph = 0;
    for (unsigned i = 0; i < samples; i++) {
        double t = (double)i / 48000.0;
        double f = f0 * (1 + 0.03 * sin(2 * M_PI * 5 * t) + 0.05 * sin(2 * M_PI * 0.7 * t));
        ph += 2 * M_PI * f / 48000.0;
        double v = 0;
        for (int h = 1; h * f < 7000; h++) {
            double fc = h * f;
            double env = 1.0 / h * (1 + 2.0 * exp(-pow((fc - 700) / 300, 2)) + 
                1.5 * exp(-pow((fc - 1800) / 400, 2)));
            v += env * sin(h * ph);
        }
        x[i] = (int16_t)(v * (0.5 + 0.5 * sin(2 * M_PI * 3 * t)) * 0.12 * 32767.0);
    }
    return x;
}

// Opus FEC: a lost frame recovered from the next packet is closer to the 
// original than the decoder's own concealment.
static void testOpusFec() {
    const unsigned n = Transcoder_Opus::BLOCK_SIZE;
    const unsigned frames = 80;
    const unsigned lostEvery = 10;
    double snrFec = 0, snrPlc = 0;
    for (double f0 : { 110.0, 180.0, 250.0 }) {
        const vector<int16_t> in = makeVoice(f0, frames * n);
        // Each transcoder decodes the same packets; they differ in how a loss 
        // is handled.
        Transcoder_Opus enc, decFec, decPlc;
        vector<vector<uint8_t>> pk(frames);
        for (unsigned f = 0; f < frames; f++) {
            pk[f].resize(MAX_VOICE_FRAME_SIZE);
            pk[f].resize(enc.encodeFrame(in.data() + f * n, n, pk[f].data(), pk[f].size()));
            assert(pk[f].size() > 0);
        }
        vector<int16_t> outFec(frames * n), outPlc(frames * n);
        for (unsigned f = 0; f < frames; f++) {
            if (f >= 20 && f % lostEvery == 0) {
                assert(decFec.decodeLost(pk[f + 1].data(), pk[f + 1].size(), 
                    outFec.data() + f * n, n));
                assert(decPlc.conceal(outPlc.data() + f * n, n));
            } else {
                assert(decFec.decode(pk[f].data(), pk[f].size(), outFec.data() + f * n, n));
                assert(decPlc.decode(pk[f].data(), pk[f].size(), outPlc.data() + f * n, n));
            }
        }
        // SNR over the lost frames, at the delay that lines them up best 
        auto snr = [&](const vector<int16_t>& out) {
            double best = -1000;
            for (unsigned d = 0; d < 400; d++) {
                double sig = 0, err = 0;
                for (unsigned f = 20; f < frames - 1; f++) {
                    if (f % lostEvery != 0)
                        continue;
                    for (unsigned i = f * n; i < (f + 1) * n; i++) {
                        const double r = in[i - d], v = out[i];
                        sig += r * r;
                        err += (v - r) * (v - r);
                    }
                }
                best = std::max(best, 10.0 * log10((sig + 1) / (err + 1)));
            }
            return best;
        };
        const double a = snr(outFec), b = snr(outPlc);
        cout << "Opus voice " << f0 << " Hz lost frame: FEC " << a << " dB, concealment " 
            << b << " dB" << endl;
        // Recovery should be clearly better than concealment
        assert(a > b + 1.0);
        snrFec += a;
        snrPlc += b;
    }
    cout << "Opus FEC averages " << snrFec / 3 << " dB, concealment " << snrPlc / 3 << " dB" << endl;
    assert(snrFec / 3 > snrPlc / 3 + 2.0);

    // Without a next packet it is the same as concealment
    {
        Transcoder_Opus a, b;
        const vector<int16_t> in = makeVoice(180, 10 * n);
        uint8_t code[MAX_VOICE_FRAME_SIZE];
        int16_t o1[n], o2[n];
        for (unsigned f = 0; f < 5; f++) {
            unsigned len = a.encodeFrame(in.data() + f * n, n, code, sizeof(code));
            assert(a.decode(code, len, o1, n) && b.decode(code, len, o2, n));
        }
        assert(a.decodeLost(nullptr, 0, o1, n));
        assert(b.conceal(o2, n));
        assert(memcmp(o1, o2, sizeof(o1)) == 0);
        // Bad size
        assert(!a.decodeLost(code, 10, o1, n - 1));
    }
}

static void testOpus() {
    const unsigned n = Transcoder_Opus::BLOCK_SIZE;
    assert(n == 960);
    assert(codecSampleRate(CODECType::IAX2_CODEC_OPUS) == 48000);
    assert(codecBlockSize(CODECType::IAX2_CODEC_OPUS) == n);

    double snr, level;
    unsigned maxPacket;
    {
        Transcoder_Opus tc;
        opusRoundTrip(tc, 1000, &snr, &level, &maxPacket);
        cout << "Opus 1 kHz SNR " << snr << " dB, level " << level 
            << " dB, max packet " << maxPacket << endl;
        assert(snr > 15.0);
        assert(fabs(level) < 1.0);
        // ~64 kbps is ~160 bytes per 20ms
        assert(maxPacket < 400);
    }
    {
        // Fullband: well above what G.722/SLIN16 can carry
        Transcoder_Opus tc;
        opusRoundTrip(tc, 15000, &snr, &level, &maxPacket);
        cout << "Opus 15 kHz level " << level << " dB" << endl;
        assert(fabs(level) < 3.0);
    }
    {
        // A lower bitrate makes smaller packets
        Transcoder_Opus tc;
        tc.setBitrate(16000);
        assert(tc.getBitrate() == 16000);
        opusRoundTrip(tc, 1000, &snr, &level, &maxPacket);
        cout << "Opus 16 kbps max packet " << maxPacket << endl;
        assert(maxPacket < 80);
        // And reset keeps working
        tc.reset();
        opusRoundTrip(tc, 1000, &snr, &level, &maxPacket);
        assert(snr > 5.0);
    }
    {
        // Complexity: the default is 9, and the lowest still carries speech
        Transcoder_Opus tc;
        assert(tc.getComplexity() == 9);
        tc.setComplexity(0);
        assert(tc.getComplexity() == 0);
        opusRoundTrip(tc, 1000, &snr, &level, &maxPacket);
        cout << "Opus complexity 0 SNR " << snr << " dB" << endl;
        assert(snr > 10.0);
        tc.setComplexity(11);
        assert(tc.getComplexity() == 10);
    }
    {
        // Process-wide defaults from the environment, for encoders made later
        std::string err;
        setenv("AMP_OPUS_COMPLEXITY", "5", 1);
        setenv("AMP_OPUS_BITRATE", "32", 1);
        assert(Transcoder_Opus::configureFromEnv(err));
        Transcoder_Opus tc;
        assert(tc.getComplexity() == 5);
        assert(tc.getBitrate() == 32000);
        setenv("AMP_OPUS_BITRATE", "48000", 1);
        assert(Transcoder_Opus::configureFromEnv(err));
        assert(Transcoder_Opus::getDefaultBitrate() == 48000);
        // A bad value changes nothing
        setenv("AMP_OPUS_COMPLEXITY", "high", 1);
        assert(!Transcoder_Opus::configureFromEnv(err));
        assert(err.find("AMP_OPUS_COMPLEXITY") != std::string::npos);
        assert(Transcoder_Opus::getDefaultComplexity() == 5);
        unsetenv("AMP_OPUS_COMPLEXITY");
        unsetenv("AMP_OPUS_BITRATE");
        Transcoder_Opus::setDefaults(Transcoder_Opus::DEFAULT_BITRATE, 
            Transcoder_Opus::DEFAULT_COMPLEXITY);
    }
    {
        Transcoder_Opus tc;
        int16_t pcm[n];
        uint8_t code[MAX_VOICE_FRAME_SIZE];
        // Concealment works with or without previous audio
        assert(tc.conceal(pcm, n));
        for (unsigned i = 0; i < n; i++)
            pcm[i] = (int16_t)(8000.0 * sin(2.0 * M_PI * 440.0 * i / 48000.0));
        unsigned len = tc.encodeFrame(pcm, n, code, sizeof(code));
        assert(len > 0);
        assert(tc.decode(code, len, pcm, n));
        assert(tc.conceal(pcm, n));
        // Wrong sizes are rejected
        assert(tc.encodeFrame(pcm, n - 1, code, sizeof(code)) == 0);
        assert(tc.encodeFrame(pcm, n, code, 0) == 0);
        pcm[0] = 1;
        assert(!tc.decode(code, len, pcm, n - 1));
        assert(!tc.decode(code, 0, pcm, n));
        assert(pcm[0] == 0);
        // A 40ms packet doesn't fit in a 20ms block
        Transcoder_Opus tc40;
        // TOC byte: config 1 (SILK NB 20ms), code 1 (two equal frames) = 40ms
        const uint8_t twoFrames[3] = { (1 << 3) | 1, 0, 0 };
        pcm[0] = 1;
        assert(!tc40.decode(twoFrames, sizeof(twoFrames), pcm, n));
        assert(pcm[0] == 0);
        // encode() wants an exact fill, which Opus won't do
        assert(!tc.encode(pcm, n, code, sizeof(code)));
    }
}

/**
 * The CODEC priority list (setCodecPriority(), the "codecPriority" setting of 
 * amp-server and amp-win). This runs last: it changes the process-wide state.
 */
static void testPriority() {
    std::vector<uint64_t> l;
    std::string err;

    // Names, case, separators, repeats
    assert(parseCodecPriority("Opus, slin16;G722 slin16", l, err));
    assert(l.size() == 3);
    assert(l[0] == CODECType::IAX2_CODEC_OPUS);
    assert(l[1] == CODECType::IAX2_CODEC_SLIN_16K);
    assert(l[2] == CODECType::IAX2_CODEC_G722);
    // An unknown name: an error, and the list isn't touched
    assert(!parseCodecPriority("opus,speex", l, err));
    assert(err.find("speex") != std::string::npos);
    assert(l.size() == 3);
    assert(parseCodecPriority("", l, err) && l.empty());

    // Not configured: the built-in order and slin16 for outgoing calls
    assert(!isCodecPriorityConfigured());

    // Opus first, slin48 left out: off. The base CODECs that aren't named go 
    // at the end, in the usual order.
    assert(parseCodecPriority("opus,g722,ulaw", l, err));
    setCodecPriority(l);
    assert(isCodecPriorityConfigured());
    assert(isCodecSupported(CODECType::IAX2_CODEC_OPUS));
    assert(isCodecSupported(CODECType::IAX2_CODEC_G722));
    assert(!isCodecSupported(CODECType::IAX2_CODEC_SLIN_48K));
    assert(codecPriorityString() == "opus,g722,ulaw,slin16,slin8,g726");
    uint64_t prefs[16];
    assert(getCodecPrefs(prefs, 16) == 6);
    assert(prefs[0] == CODECType::IAX2_CODEC_OPUS);
    // slin48 has no CODEC_PREFS letter; the others go out in order
    char buf[16];
    makeCodecPrefString(buf, sizeof(buf));
    assert(std::string(buf) == "fODPHN");

    // An incoming call: the caller's wishes first, then ours
    const uint64_t asl3 = CODECType::IAX2_CODEC_G711_ULAW | CODECType::IAX2_CODEC_SLIN_16K |
        CODECType::IAX2_CODEC_G722 | CODECType::IAX2_CODEC_OPUS;
    const unsigned n = getCodecPrefs(prefs, 16);
    assert(assignCodec(asl3, CODECType::IAX2_CODEC_SLIN_16K, 0, 0, getSupportedCodecs(), 
        prefs, n) == CODECType::IAX2_CODEC_SLIN_16K);
    assert(assignCodec(asl3, 0, 0, 0, getSupportedCodecs(), prefs, n) == 
        CODECType::IAX2_CODEC_OPUS);

    // slin48 only where it is wanted, and then where it is put
    assert(parseCodecPriority("opus,slin48,slin16", l, err));
    setCodecPriority(l);
    assert(isCodecSupported(CODECType::IAX2_CODEC_SLIN_48K));
    assert(!isCodecSupported(CODECType::IAX2_CODEC_G722));
    assert(codecPriorityString() == "opus,slin48,slin16,slin8,ulaw,g726");

    // setCodecEnabled() still works with a list: a new CODEC goes last
    setCodecEnabled(CODECType::IAX2_CODEC_G722, true);
    assert(codecPriorityString() == "opus,slin48,slin16,slin8,ulaw,g726,g722");
    setCodecEnabled(CODECType::IAX2_CODEC_OPUS, false);
    assert(codecPriorityString() == "slin48,slin16,slin8,ulaw,g726,g722");
    cout << "testPriority OK" << endl;
}

int main(int,const char**) {
    testPrefLetters();
    testWide();
    testSubclass();
    testResolveIEs();
    testPrefsAndOptional();
    testAssignment();
    testFrameSizes();
    testSeveralDesired();
    testAppAuth();
    testG722();
    testOpus();
    testOpusFec();
    testPriority();
    cout << "All codec tests passed" << endl;
    return 0;
}
