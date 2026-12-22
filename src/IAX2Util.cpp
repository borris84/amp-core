/**
 * Copyright (C) 2025, Bruce MacKinnon KC1FSZ
 * Copyright (C) 2026, Patrick Perdue, N2DYI
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */
#include <ctime>
#include <cstdint>
#include <cstring>
#include <cctype>

#include "kc1fsz-tools/Common.h"

#include "IAX2Util.h"

using namespace std;

namespace kc1fsz {

uint32_t makeIAX2Time() {
    /*
        The data
        field of a DATETIME information element is four octets long and
        stores the time as follows: the 5 least significant bits are seconds,
        the next 6 least significant bits are minutes, the next least
        significant 5 bits are hours, the next least significant 5 bits are
        the day of the month, the next least significant 4 bits are the
        month, and the most significant 7 bits are the year.  The year is
        offset from 2000, and the month is a 1-based index (i.e., January ==
        1, February == 2, etc.).  The timezone of the clock MUST be UTC to
        avoid confusion between the peers.    
    */
    time_t now_c_style = time(0);
    tm* t = gmtime(&now_c_style);
    // Extract individual components.  
    uint32_t result = 0;
    // Please see: https://cplusplus.com/reference/ctime/tm    
    result |= (t->tm_sec  &       0b11111);
    result |= (t->tm_min  &       0b111111) << 5;
    result |= (t->tm_hour &       0b11111) << (5 + 6);
    result |= (t->tm_mday &       0b11111) << (5 + 6 + 5);
    // tm month is 0-based and IAX2 month is 1-based
    result |= ((t->tm_mon + 1) &  0b1111) << (5 + 6 + 5 + 5);
    // tm year is offset from 1900 and IAX2 year is offset from 2000
    result |= ((t->tm_year - 100) & 0b1111111) << (5 + 6 + 5 + 5 + 4);
    return result;
}

const char* iax2TypeDesc(uint8_t type, uint8_t subclass) {
    if (type == 2) {
        if (subclass == 4) 
            return "VOICE";
    } else if (type == 4) {
        if (subclass == 4) 
            return "ANSWER";
        else if (subclass == 12) 
            return "KEY_RADIO";
        else if (subclass == 13) 
            return "UNKEY_RADIO";
        // NOT IN RFC
        else if (subclass == 255) 
            return "STOP_SOUNDS";
    } else if (type == 6) {
        if (subclass == 1) 
            return "NEW";
        else if (subclass == 2) 
            return "PING";
        else if (subclass == 3) 
            return "PONG";
        else if (subclass == 4) 
            return "ACK";
        else if (subclass == 5) 
            return "HANGUP";
        else if (subclass == 6) 
            return "REJECT";
        else if (subclass == 7) 
            return "ACCEPT";
        else if (subclass == 8) 
            return "AUTHREQ";
        else if (subclass == 9) 
            return "AUTHREP";
        else if (subclass == 0x0a) 
            return "INVAL";
        else if (subclass == 11) 
            return "LAGRQ";
        else if (subclass == 12) 
            return "LAGRP";
        else if (subclass == 0x12) 
            return "VNAK";
        else if (subclass == IAX2_SUBCLASS_IAX_POKE) 
            return "POKE";
        // NOT IN THE RFC
        else if (subclass == IAX2_SUBCLASS_IAX_CALLTOKEN) 
            return "CALLTOKEN";
    } else if (type == 7) {
        if (subclass == 0) 
            return "TEXT";
    } else if (type == 12) {
        return "DTMFPRESS";
    } else if (type == 1) {
        return "DTMF";
    } else if (type == 10) {
        return "COMFORT";
    }
    return "(UNKNOWN)";
}

int compareSeqWrap(uint8_t a, uint8_t b) {
    if (a == b)
        return 0;
    else if (a < 0x80) {
        if (b > a && b < a + 0x80)
            return -1;
        else 
            return 1;
    } else {
        if (b < a && b > a - 0x80)
            return 1;
        else
            return -1;
    }
}

/**
 * The CODECs that are always available.
 */
static const uint64_t BASE_CODECS = CODECType::IAX2_CODEC_G711_ULAW | 
    CODECType::IAX2_CODEC_SLIN_8K | CODECType::IAX2_CODEC_SLIN_16K | 
    CODECType::IAX2_CODEC_G726_AAL2;
/**
 * The CODECs that can be turned on/off via setCodecEnabled().
 */
static const uint64_t OPTIONAL_CODECS = CODECType::IAX2_CODEC_G722 |
    CODECType::IAX2_CODEC_OPUS | CODECType::IAX2_CODEC_SLIN_48K;

static uint64_t enabledCodecs = BASE_CODECS;

/**
 * @returns The bitmask of all of the CODECs supported.
 */
uint64_t getSupportedCodecs() { 
    return enabledCodecs;
}

/**
 * The order set by setCodecPriority() (empty: the built-in order)
 */
static std::vector<uint64_t> codecPriority;
static bool codecPriorityConfigured = false;

/**
 * The built-in order: widest band first, and within a band lossless before lossy.
 */
static const uint64_t BUILT_IN_ORDER[] = {
    CODECType::IAX2_CODEC_SLIN_48K,
    CODECType::IAX2_CODEC_OPUS,
    CODECType::IAX2_CODEC_SLIN_16K,
    CODECType::IAX2_CODEC_G722,
    CODECType::IAX2_CODEC_SLIN_8K,
    CODECType::IAX2_CODEC_G711_ULAW,
    CODECType::IAX2_CODEC_G726_AAL2
};

static const struct { const char* name; uint64_t codec; } CODEC_NAMES[] = {
    { "opus", CODECType::IAX2_CODEC_OPUS },
    { "slin48", CODECType::IAX2_CODEC_SLIN_48K },
    { "g722", CODECType::IAX2_CODEC_G722 },
    { "slin16", CODECType::IAX2_CODEC_SLIN_16K },
    { "slin8", CODECType::IAX2_CODEC_SLIN_8K },
    { "ulaw", CODECType::IAX2_CODEC_G711_ULAW },
    { "g726", CODECType::IAX2_CODEC_G726_AAL2 }
};

void setCodecPriority(const std::vector<uint64_t>& codecs) {
    codecPriority.clear();
    uint64_t optional = 0;
    for (uint64_t c : codecs) {
        if (((c & (BASE_CODECS | OPTIONAL_CODECS)) == 0) || (c & (c - 1)) != 0)
            continue;
        bool seen = false;
        for (uint64_t p : codecPriority)
            seen = seen || p == c;
        if (seen)
            continue;
        codecPriority.push_back(c);
        if (c & OPTIONAL_CODECS)
            optional |= c;
    }
    // The base CODECs are always offered
    for (uint64_t c : BUILT_IN_ORDER) {
        if ((c & BASE_CODECS) == 0)
            continue;
        bool seen = false;
        for (uint64_t p : codecPriority)
            seen = seen || p == c;
        if (!seen)
            codecPriority.push_back(c);
    }
    enabledCodecs = BASE_CODECS | optional;
    codecPriorityConfigured = true;
}

bool isCodecPriorityConfigured() {
    return codecPriorityConfigured;
}

bool parseCodecPriority(const std::string& text, std::vector<uint64_t>& codecs, 
    std::string& err) {
    std::vector<uint64_t> result;
    std::string word;
    for (size_t i = 0; i <= text.size(); i++) {
        const char c = i < text.size() ? text[i] : ',';
        if (c == ',' || c == ' ' || c == '\t' || c == ';') {
            if (word.empty())
                continue;
            uint64_t codec = 0;
            for (const auto& n : CODEC_NAMES)
                if (word == n.name)
                    codec = n.codec;
            if (codec == 0) {
                err = "unknown CODEC \"" + word + "\" (the CODECs are opus, slin48, g722, "
                    "slin16, slin8, ulaw and g726)";
                return false;
            }
            bool seen = false;
            for (uint64_t r : result)
                seen = seen || r == codec;
            if (!seen)
                result.push_back(codec);
            word.clear();
        }
        else 
            word += (char)std::tolower((unsigned char)c);
    }
    codecs = result;
    return true;
}

const char* codecPriorityName(uint64_t codec) {
    for (const auto& n : CODEC_NAMES)
        if (n.codec == codec)
            return n.name;
    return "";
}

std::string codecPriorityString() {
    uint64_t prefs[16];
    const unsigned n = getCodecPrefs(prefs, 16);
    std::string result;
    for (unsigned i = 0; i < n; i++) {
        if (!result.empty())
            result += ",";
        result += codecPriorityName(prefs[i]);
    }
    return result;
}

void setCodecEnabled(CODECType type, bool enabled) {
    if ((type & OPTIONAL_CODECS) == 0)
        return;
    if (enabled)
        enabledCodecs |= type;
    else 
        enabledCodecs &= ~(uint64_t)type;
    // (with a priority list, a CODEC turned on here that isn't in it goes last)
    if (enabled && codecPriorityConfigured) {
        bool seen = false;
        for (uint64_t p : codecPriority)
            seen = seen || p == (uint64_t)type;
        if (!seen)
            codecPriority.push_back(type);
    }
}

bool isCodecSupported(CODECType type) {
    return (type & getSupportedCodecs()) != 0;
}

unsigned maxVoiceFrameSize(CODECType type) {
    if (type == CODECType::IAX2_CODEC_GSM_FULL)
        // (not offered on IAX2: used by EchoLink)
        return 33;
    else if (type == CODECType::IAX2_CODEC_G726_AAL2)
        return 80;
    else if (type == CODECType::IAX2_CODEC_G711_ULAW)
        return 160;
    else if (type == CODECType::IAX2_CODEC_SLIN_8K)
        return 160 * 2;
    else if (type == CODECType::IAX2_CODEC_G722)
        // 64 kbit/s * 20ms
        return 160;
    else if (type == CODECType::IAX2_CODEC_SLIN_16K)
        return 160 * 2 * 2;
    else if (type == CODECType::IAX2_CODEC_SLIN_48K)
        // 20ms of 48k 16-bit
        return 960 * 2;
    else if (type == CODECType::IAX2_CODEC_OPUS)
        // Variable, this is the largest Opus frame
        return MAX_OPUS_FRAME_SIZE;
    else
        return 0;
}

bool isVariableFrameSize(CODECType type) {
    return type == CODECType::IAX2_CODEC_OPUS;
}

bool isValidVoiceFrameSize(CODECType type, unsigned payloadLen) {
    const unsigned max = maxVoiceFrameSize(type);
    if (max == 0)
        return false;
    if (isVariableFrameSize(type))
        return payloadLen >= 1 && payloadLen <= max;
    else
        return payloadLen == max;
}

unsigned codecSampleRate(CODECType type) {
    if (type == CODECType::IAX2_CODEC_G711_ULAW)
        return 8000;
    else if (type == CODECType::IAX2_CODEC_G726_AAL2)
        return 8000;
    else if (type == CODECType::IAX2_CODEC_GSM_FULL)
        return 8000;
    else if (type == CODECType::IAX2_CODEC_SLIN_8K)
        return 8000;
    else if (type == CODECType::IAX2_CODEC_G722)
        return 16000;
    else if (type == CODECType::IAX2_CODEC_SLIN_16K)
        return 16000;
    else if (type == CODECType::IAX2_CODEC_SLIN_48K)
        return 48000;
    else if (type == CODECType::IAX2_CODEC_PCM_48K)
        return 48000;
    // Opus always decodes/encodes at 48K here, whatever the packet's 
    // internal bandwidth
    else if (type == CODECType::IAX2_CODEC_OPUS)
        return 48000;
    else 
        return 0;
}

/**
 * Fills in the array with the CODECs that are supported in preference order.
 * @returns The number of CODECs currently supported.
 */
unsigned getCodecPrefs(uint64_t* codecs, unsigned codecsCapacity) {
    unsigned count = 0;
    if (codecPriorityConfigured) {
        for (unsigned i = 0; i < codecPriority.size() && count < codecsCapacity; i++)
            if (codecPriority[i] & getSupportedCodecs())
                codecs[count++] = codecPriority[i];
        return count;
    }
    for (unsigned i = 0; i < sizeof(BUILT_IN_ORDER) / sizeof(BUILT_IN_ORDER[0]) && count < codecsCapacity; i++)
        if (BUILT_IN_ORDER[i] & getSupportedCodecs())
            codecs[count++] = BUILT_IN_ORDER[i];
    return count;
}

unsigned codecBlockSize(CODECType type) {
    return codecSampleRate(type) / 50;
}

/**
 * This is Asterisk's iax2_supported_formats[] table (channels/iax2/codec_pref.c),
 * through OPUS. The CODEC_PREFS letter is 'A' + the 1-based index in this 
 * table. Asterisk comment: "Due to a misunderstanding in how codec 
 * preferences are stored, this list starts at 'B', not 'A'".
 *
 * Entries that are 0 are reserved, placeholders, or non-audio formats 
 * (video/text) that we never negotiate.
 */
static const uint64_t prefOrder[] = {
    0x00000001, // 'B' G723
    0x00000002, // 'C' GSM
    0x00000004, // 'D' ULAW
    0x00000008, // 'E' ALAW
    0x00000800, // 'F' G726 (RFC 3551 packing, not AAL2)
    0x00000020, // 'G' ADPCM
    0x00000040, // 'H' SLIN
    0x00000080, // 'I' LPC10
    0x00000100, // 'J' G729
    0x00000200, // 'K' SPEEX
    0x0000000200000000ULL, // 'L' SPEEX16
    0x00000400, // 'M' ILBC
    0x00000010, // 'N' G726_AAL2
    0x00001000, // 'O' G722
    0x00008000, // 'P' SLIN16
    0,          // 'Q' JPEG
    0,          // 'R' PNG
    0,          // 'S' H261
    0,          // 'T' H263
    0,          // 'U' H263P
    0,          // 'V' H264
    0,          // 'W' MP4
    0,          // 'X' T140_RED
    0,          // 'Y' T140
    0x00002000, // 'Z' SIREN7
    0x00004000, // '[' SIREN14
    0,          // (backslash) reserved, was TESTLAW
    0x0000000100000000ULL, // ']' G719
    0,          // '^' placeholder
    0,          // '_' placeholder
    0,          // '`' placeholder
    0,          // 'a' placeholder
    0,          // 'b' placeholder
    0,          // 'c' placeholder
    0,          // 'd' placeholder
    0,          // 'e' placeholder
    0x0000000400000000ULL, // 'f' OPUS
    // Everything after this (VP8, ...) is video/etc.
};
static const unsigned prefOrderLen = sizeof(prefOrder) / sizeof(prefOrder[0]);

char codecMaskToLetter(uint64_t mask) {
    if (mask == 0)
        return 0;
    for (unsigned i = 0; i < prefOrderLen; i++)
        if (prefOrder[i] == mask)
            return (char)('B' + i);
    return 0;
}

uint64_t codecLetterToMask(char letter) {
    if (letter < 'B')
        return 0;
    unsigned ix = (unsigned)letter - (unsigned)'B';
    if (ix >= prefOrderLen)
        return 0;
    return prefOrder[ix];
}

unsigned makeCodecPrefString(char* buf, unsigned bufCapacity) {
    if (bufCapacity == 0)
        return 0;
    uint64_t prefs[16];
    const unsigned prefCount = getCodecPrefs(prefs, 16);
    unsigned len = 0;
    for (unsigned i = 0; i < prefCount && len + 1 < bufCapacity; i++) {
        char c = codecMaskToLetter(prefs[i]);
        if (c)
            buf[len++] = c;
    }
    buf[len] = 0;
    return len;
}

uint8_t compressCodecSubclass(uint64_t codec) {
    if (codec < 0x80)
        return (uint8_t)codec;
    // Find the highest bit that is set 
    for (unsigned i = 63; i >= 7; i--)
        if (codec & (1ULL << i))
            return 0x80 | (uint8_t)i;
    return 0;
}

uint64_t uncompressCodecSubclass(uint8_t subclass) {
    if (subclass & 0x80) {
        // Asterisk's "compressed -1"
        if (subclass == 0xff)
            return 0;
        // Same mask as Asterisk's IAX_MAX_SHIFT
        return 1ULL << (subclass & 0x3f);
    }
    return subclass;
}

bool isLegacyAmpersandWideCodec(uint32_t narrow, uint64_t wide) {
    return narrow != (uint32_t)(wide & 0xffffffffULL);
}

bool resolveCodecIEs(bool haveNarrow, uint32_t narrow, bool haveWide, uint64_t wide,
    uint64_t* codecs, bool* legacyAmpersand) {
    if (legacyAmpersand)
        *legacyAmpersand = false;
    if (haveNarrow && haveWide) {
        if (isLegacyAmpersandWideCodec(narrow, wide)) {
            // The 64-bit version is bad, use the 32-bit version
            if (legacyAmpersand)
                *legacyAmpersand = true;
            *codecs = narrow;
        } else {
            // They agree, so the 64-bit version adds any CODECs above bit 31
            *codecs = wide;
        }
        return true;
    }
    if (haveNarrow) {
        *codecs = narrow;
        return true;
    }
    if (haveWide) {
        *codecs = wide;
        return true;
    }
    return false;
}

unsigned parseCodecPref(const char* prefList, uint64_t* codecs, unsigned codecsCapacity,
    bool legacyAmpersand) {
    unsigned count = 0;
    while (*prefList != 0 && count < codecsCapacity) {
        uint64_t codec;
        if (legacyAmpersand) {
            // Old Ampersand mapping: 'B' + bit position (32-bit only)
            unsigned bit = (unsigned char)*prefList - (unsigned)'B';
            codec = (*prefList >= 'B' && bit < 32) ? (1ULL << bit) : 0;
        } else {
            codec = codecLetterToMask(*prefList);
        }
        if (codec)
            codecs[count++] = codec;
        prefList++;
    }
    return count;
}

uint64_t assignCodec(uint64_t callerCapability, 
    uint64_t callerDesire,
    const uint64_t* callerPrefs, unsigned callerPrefsLen,
    uint64_t calleeCapability,
    const uint64_t* calleePrefs, unsigned calleePrefsLen) {
    // First try to match the caller's desire. It should be one CODEC, but some
    // apps send several (ex: 0x44, ulaw and slin8): then one of those, by the 
    // preferences (a call has one CODEC; with two, no voice frame matches it).
    const uint64_t desire = callerDesire & calleeCapability;
    if (desire != 0 && (desire & (desire - 1)) == 0)
        return desire;
    if (desire != 0) {
        for (unsigned i = 0; i < callerPrefsLen; i++)
            if (callerPrefs[i] & desire)
                return callerPrefs[i];
        for (unsigned i = 0; i < calleePrefsLen; i++)
            if (calleePrefs[i] & desire)
                return calleePrefs[i];
        return desire & (~desire + 1);
    }
    // Next go by the caller's preferences
    for (unsigned i = 0; i < callerPrefsLen; i++)        
        if (callerPrefs[i] & callerCapability & calleeCapability)
            return callerPrefs[i];
    // If there is no match then go by the callee's preferences
    for (unsigned i = 0; i < calleePrefsLen; i++)        
        if (calleePrefs[i] & callerCapability & calleeCapability)
            return calleePrefs[i];
    return 0;
}

void fillCodecWide(uint64_t types, char* buf) {
    // Version
    buf[0] = 0;
    // 64-bit bitfield, network byte order
    for (unsigned i = 0; i < 8; i++)
        buf[1 + i] = (char)((types >> (56 - 8 * i)) & 0xff);
}

bool parseCodecWide(const uint8_t* buf, unsigned len, uint64_t* codecs) {
    if (len != 9 || buf[0] != 0)
        return false;
    uint64_t v = 0;
    for (unsigned i = 0; i < 8; i++)
        v = (v << 8) | (uint64_t)buf[1 + i];
    *codecs = v;
    return true;
}

static bool isAlnumAscii(char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
}

// Tokens are escaped when they are put into the validation URL, so 
// anything printable is allowed except the TOKEN/CALLSIGN separator. 
// NOTE: Legacy WebTransceiver tokens are a substring of the account 
// password hash, so they aren't guaranteed to be alphanumeric.
static bool isTokenChar(char c) {
    return c > 0x20 && c < 0x7f && c != '/';
}

static char toUpperAscii(char c) {
    return (c >= 'a' && c <= 'z') ? (char)(c - 'a' + 'A') : c;
}

bool parseAppAuthCallingName(const char* callingName, 
    char* token, unsigned tokenCapacity,
    char* callsign, unsigned callsignCapacity) {

    if (tokenCapacity == 0 || callsignCapacity == 0)
        return false;
    token[0] = 0;
    callsign[0] = 0;

    // Per ASL002 all strings are at most 64 characters
    const unsigned maxLen = 64;
    unsigned i = 0;
    unsigned tokenLen = 0;
    for (; callingName[i] != 0 && callingName[i] != '/'; i++) {
        if (!isTokenChar(callingName[i]) || tokenLen >= maxLen || 
            tokenLen + 1 >= tokenCapacity)
            return false;
        token[tokenLen++] = callingName[i];
    }
    token[tokenLen] = 0;
    if (tokenLen == 0)
        return false;

    if (callingName[i] == '/') {
        i++;
        unsigned callsignLen = 0;
        for (; callingName[i] != 0; i++) {
            if (!isAlnumAscii(callingName[i]) || callsignLen >= maxLen || 
                callsignLen + 1 >= callsignCapacity)
                return false;
            callsign[callsignLen++] = toUpperAscii(callingName[i]);
        }
        callsign[callsignLen] = 0;
    }
    return true;
}

bool interpretAppAuthResponse(const char* response, const char* presentedCallsign,
    char* validatedCallsign, unsigned validatedCallsignCapacity) {

    if (validatedCallsignCapacity == 0)
        return false;
    validatedCallsign[0] = 0;

    // Anything that doesn't start with OHYES is a failure (this includes 
    // the empty string and "?")
    if (strncmp(response, "OHYES", 5) != 0)
        return false;

    // The callsign follows. Stop at any whitespace/control character.
    const char* p = response + 5;
    unsigned len = 0;
    for (; *p != 0 && isAlnumAscii(*p); p++) {
        if (len + 1 >= validatedCallsignCapacity)
            return false;
        validatedCallsign[len++] = toUpperAscii(*p);
    }
    validatedCallsign[len] = 0;
    if (len == 0)
        return false;

    // Legacy clients don't present a callsign, so we take the API's word
    if (presentedCallsign == 0 || presentedCallsign[0] == 0)
        return true;

    // Otherwise the callsigns must match
    if (strlen(presentedCallsign) != len)
        return false;
    for (unsigned i = 0; i < len; i++)
        if (toUpperAscii(presentedCallsign[i]) != validatedCallsign[i])
            return false;
    return true;
}

IAXURIParameters parseIAXURI(const char* uri) {

    // Starts off in invalid state
    IAXURIParameters result = { 0 };
    // Defaults
    result.port = 4569;

    int state = 0;
    unsigned optr = 0;
    char acc[64] = { 0 };

    // Make sure the schema is right
    bool schemaValid = (strlen(uri) > 4 && uri[0] == 'i' && uri[1] == 'a' && uri[2] == 'x' &&
        uri[3] == ':');
    if (!schemaValid)
        return result;

    for (unsigned i = 4; i < strlen(uri); i++) {

        char c = uri[i];        
        //cout << i << " " << state << " [" << c << "]" << endl;

        // This is the state at the start
        if (state == 0) {
            if (c == '@') {
                strcpyLimited(result.username, acc, sizeof(result.username));
                memset(acc, 0, sizeof(acc));
                optr = 0;
                state = 1;
            }
            else if (c == ':') {
                strcpyLimited(result.hostname, acc, sizeof(result.hostname));
                memset(acc, 0, sizeof(acc));
                optr = 0;
                state = 2;
            }
            else if (c == '/') {
                strcpyLimited(result.hostname, acc, sizeof(result.hostname));
                memset(acc, 0, sizeof(acc));
                optr = 0;
                state = 3;
            }
            else if (c == ' ') { }
            else {
                if (optr < sizeof(acc) - 1) 
                    acc[optr++] = c;
            }
        }
        // Have seen @
        else if (state == 1) {
            if (c == '@') {
                return result;
            }
            else if (c == ':') {
                strcpyLimited(result.hostname, acc, sizeof(result.hostname));
                memset(acc, 0, sizeof(acc));
                optr = 0;
                state = 2;
            }
            else if (c == '/') {
                strcpyLimited(result.hostname, acc, sizeof(result.hostname));
                memset(acc, 0, sizeof(acc));
                optr = 0;
                state = 3;
            }
            else if (c == ' ') { }
            else {
                if (optr < sizeof(acc) - 1) 
                    acc[optr++] = c;
            }
        }
        // Have seen :
        else if (state == 2) {
            if (c == '@' || c == ':') {
                return result;
            }
            else if (c == '/') {
                result.port = std::atoi(acc);
                memset(acc, 0, sizeof(acc));
                optr = 0;
                state = 3;
            }
            else if (c == ' ') { }
            else {
                if (optr < sizeof(acc) - 1) 
                    acc[optr++] = c;
            }
        }
        // Have seen /
        else if (state == 3) {
            if (c == ',') {
                strcpyLimited(result.number, acc, sizeof(result.number));
                memset(acc, 0, sizeof(acc));
                optr = 0;
                state = 4;
            }
            else if (c == ' ') { }
            else {
                if (optr < sizeof(acc) - 1) 
                    acc[optr++] = c;
            }
        }
        // Have seen first ,
        else if (state == 4) {
            if (c == ',') {
                strcpyLimited(result.password, acc, sizeof(result.password));
                memset(acc, 0, sizeof(acc));
                optr = 0;
                state = 5;
            }
            else if (c == ' ') { }
            else {
                if (optr < sizeof(acc) - 1) 
                    acc[optr++] = c;
            }
        }
        // Have seen second ,
        else if (state == 5) {
            if (c == ' ') { }
            else if (optr < sizeof(acc) - 1) 
                acc[optr++] = c;
        }
    }

    // Deal with the final part

    if (state == 0 || state == 1)
        strcpyLimited(result.hostname, acc, sizeof(result.hostname));
    // Have seen :
    else if (state == 2)
        result.port = std::atoi(acc);
    // Have seen /
    else if (state == 3)
        strcpyLimited(result.number, acc, sizeof(result.number));
    // Have seen first ,
    else if (state == 4)
        strcpyLimited(result.password, acc, sizeof(result.password));

    result.valid = true;
    return result;
}

}
