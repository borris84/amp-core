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
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace kc1fsz {

/**
 * Creates a date/time following the standard in RFC 5456 
 * Section 8.6.28.
 * 
 * See: https://datatracker.ietf.org/doc/html/rfc5456#section-8.6.28
 */
uint32_t makeIAX2Time();

/**
 * Helpful for debug.
 */
const char* iax2TypeDesc(uint8_t type, uint8_t subclass);

enum FrameType {
    IAX2_TYPE_DTMF = 0x01,
    IAX2_TYPE_VOICE = 0x02,
    IAX2_TYPE_CONTROL = 0x04,
    IAX2_TYPE_IAX = 0x06,
    IAX2_TYPE_TEXT = 0x07,
    // NOT IN RFC
    IAX2_TYPE_DTMF2 = 0x0c
};

enum IAXSubclass {
    IAX2_SUBCLASS_IAX_NEW = 0x01,
    IAX2_SUBCLASS_IAX_PING = 0x02,
    IAX2_SUBCLASS_IAX_PONG = 0x03,
    IAX2_SUBCLASS_IAX_ACK = 0x04,
    IAX2_SUBCLASS_IAX_HANGUP = 0x05,
    IAX2_SUBCLASS_IAX_REJECT = 0x06,
    IAX2_SUBCLASS_IAX_ACCEPT = 0x07,
    IAX2_SUBCLASS_IAX_AUTHREQ = 0x08,
    IAX2_SUBCLASS_IAX_AUTHREP = 0x09,
    IAX2_SUBCLASS_IAX_INVAL = 0x0a,
    IAX2_SUBCLASS_IAX_LAGRQ = 0x0b,
    IAX2_SUBCLASS_IAX_LAGRP = 0x0c,
    IAX2_SUBCLASS_IAX_REGREQ = 0x0d,
    IAX2_SUBCLASS_IAX_REGAUTH = 0x0e,
    IAX2_SUBCLASS_IAX_REGACK = 0x0f,
    IAX2_SUBCLASS_IAX_REGREJ = 0x10,
    IAX2_SUBCLASS_IAX_REGREL = 0x11,
    IAX2_SUBCLASS_IAX_VNAK = 0x12,
    IAX2_SUBCLASS_IAX_POKE = 0x1e,
    // NOT IN RFC
    IAX2_SUBCLASS_IAX_CALLTOKEN = 40
};

enum ControlSubclass {
    IAX2_SUBCLASS_CONTROL_ANSWER = 0x04,
    IAX2_SUBCLASS_CONTROL_UNKEY = 0x0d,
    // NOT IN RFC
    IAX2_SUBCLASS_CONTROL_STOP_SOUNDS = 255
};

// See: https://datatracker.ietf.org/doc/html/rfc5457#page-19
// These bit positions match Asterisk's AST_FORMAT_xxx bitfield
// (include/asterisk/format_compatibility.h).
//
// The bitfield is 64 bits wide. Some CODECs (G.719, SPEEX16, OPUS) live
// above bit 31, so they can only be carried in the 64-bit
// CAPABILITY2/FORMAT2 IEs; the 32-bit IEs get the lower half.
enum CODECType : uint64_t {
    IAX2_CODEC_UNKNOWN    = 0,
    IAX2_CODEC_GSM_FULL   = 0x00000002,
    IAX2_CODEC_G711_ULAW  = 0x00000004,
    IAX2_CODEC_G711_ALAW  = 0x00000008,
    // 8k
    IAX2_CODEC_G726_AAL2  = 0x00000010,
    // (8k 16-bit SLIN, little endian)
    IAX2_CODEC_SLIN_8K    = 0x00000040,
    // 16k G.722 at 64 kbit/s (one byte per pair of 16k samples)
    IAX2_CODEC_G722       = 0x00001000,
    // (16k 16-bit SLIN, little endian)
    IAX2_CODEC_SLIN_16K   = 0x00008000,
    // (48k 16-bit SLIN, little endian)
    // NOT OFFICIAL! Asterisk has no IAX2 bit (or CODEC_PREFS letter) for
    // slin48, so on the wire this only works between Ampersand nodes. 
    // Asterisk doesn't use bit 29 and ignores it in a capability.
    IAX2_CODEC_SLIN_48K   = 0x20000000,
    // 16-bit PCM audio in native format
    // NOT OFFICIAL!
    IAX2_CODEC_PCM_48K    = 0x40000000,
    // 48k Opus, one raw Opus packet per voice frame (Asterisk AST_FORMAT_OPUS).
    IAX2_CODEC_OPUS       = 0x0000000400000000ULL
};

/**
 * @returns True if the specified CODEC is supported
 */
bool isCodecSupported(CODECType type);

/**
 * @returns The bitmask of all of the CODECs supported.
 */
uint64_t getSupportedCodecs();

/**
 * Enables/disables an optional CODEC process-wide. At the moment the
 * only optional CODEC is G.722, which is disabled by default.
 */
void setCodecEnabled(CODECType type, bool enabled);

/**
 * Sets which CODECs are offered and in what order (a program's "codecPriority"
 * setting). The optional CODECs (G.722, Opus, 48K linear) are offered only if
 * they are in the list. The base CODECs (ulaw, slin8, slin16, G.726) are always
 * offered: those that aren't in the list go at the end, in the usual order.
 * Once this is called, an outgoing call asks for the first CODEC of the list
 * (otherwise it asks for slin16).
 *
 * Without a call to this, the optional CODECs follow setCodecEnabled() and the
 * order is the built-in one.
 */
void setCodecPriority(const std::vector<uint64_t>& codecs);

/**
 * @returns true once setCodecPriority() has been called.
 */
bool isCodecPriorityConfigured();

/**
 * Parses a CODEC priority setting: CODEC names separated by commas or spaces,
 * first the most wanted. The names (case doesn't matter): opus, slin48, g722,
 * slin16, slin8, ulaw, g726. A name that appears twice counts once.
 * @param err Set to the reason when the text can't be used.
 * @returns false if a name isn't known (codecs is then left alone).
 */
bool parseCodecPriority(const std::string& text, std::vector<uint64_t>& codecs, 
    std::string& err);

/**
 * @returns The name of a CODEC as parseCodecPriority() takes it, or "" if it
 * isn't one of those.
 */
const char* codecPriorityName(uint64_t codec);

/**
 * The CODECs that are offered now, in order, as a codecPriority setting 
 * (ex: "opus,slin16,slin8,ulaw,g726").
 */
std::string codecPriorityString();

/**
 * Fills in the array with the CODECs that are supported in preference order.
 * @returns The number of CODECs currently supported.
 */
unsigned getCodecPrefs(uint64_t* codecs, unsigned codecsCapacity);

/**
 * The largest voice frame payload (in bytes) of any CODEC. This must fit
 * in the body of a full frame (IAX2FrameFull::MAX_BODY_LEN) since a voice
 * frame can be sent either way. This is 20ms of SLIN_48K. (The largest 
 * Opus frame is 1275, RFC 6716 Section 3.2.1.)
 *
 * NOTE: This is bigger than a 1500 byte Ethernet MTU, so SLIN_48K frames
 * are IP-fragmented.
 */
static constexpr unsigned MAX_VOICE_FRAME_SIZE = 960 * 2;
static constexpr unsigned MAX_OPUS_FRAME_SIZE = 1275;

/**
 * @returns Frame size in bytes, or 0 for an unknown CODEC. For a
 * variable-size CODEC (see isVariableFrameSize()) this is the largest
 * frame accepted.
 */
unsigned maxVoiceFrameSize(CODECType type);

/**
 * @returns true if the CODEC produces voice frames of varying size
 * (ex: OPUS). Every frame of a fixed-size CODEC is exactly
 * maxVoiceFrameSize() bytes.
 */
bool isVariableFrameSize(CODECType type);

/**
 * Checks the payload length of a voice frame (full or mini frame, not
 * counting the header) against the CODEC. A fixed-size CODEC needs exactly
 * maxVoiceFrameSize() bytes; a variable-size CODEC needs 1 to
 * maxVoiceFrameSize() bytes.
 * @returns false if the length is wrong or the CODEC is unknown.
 */
bool isValidVoiceFrameSize(CODECType type, unsigned payloadLen);

unsigned codecSampleRate(CODECType type);

/**
 * @returns The number of samples in a frame.
 */
unsigned codecBlockSize(CODECType type);

enum IEType {
    IAX2_IE_CALLING_NUMBER = 0x02,
    IAX2_IE_CALLING_NAME = 0x04,
    IAX2_IE_USERNAME = 0x06,
    /** Actual CODEC capability */
    IAX2_IE_CAPABILITY = 0x08,
    IAX2_IE_FORMAT = 0x09,
    IAX2_IE_LANGUAGE = 0x0a,
    IAX2_IE_VERSION = 0x0b,
    IAX2_IE_AUTHMETHODS = 0x0e,
    IAX2_IE_CHALLENGE = 0x0f,
    IAX2_IE_MD5_RESULT = 0x10,
    IAX2_IE_APPARENT_ADDR = 0x12,
    IAX2_IE_REFRESH = 0x13,
    IAX2_IE_CAUSE = 0x16,
    IAX2_IE_DATETIME = 0x1f,
    // NOTE: Not in IANA yet, working on getting this registered
    IAX2_IE_ED25519_RESULT = 0x20,
    // NOTE: Not in IANA yet
    IAX2_IE_TARGET_ADDR = 0x21,
    IAX2_IE_TARGET_ADDR2 = 0x22,
    IAX2_IE_CAUSECODE = 0x2a,
    IAX2_IE_CODEC_PREFS = 0x2d,
    // NOTE: NOT IN IANA! These are Asterisk's CAPABILITY2/FORMAT2: a
    // one-byte version (0) followed by a 64-bit big-endian bitfield.
    // IMPORTANT: Asterisk lets these override the 32-bit versions.
    IAX2_IE_CAPABILITY_WIDE = 0x37,
    IAX2_IE_FORMAT_WIDE = 0x38
};

/**
 * A strange kind of comparison that takes into account wrapping,
 * assuming that the two values are within 128 of each other.
 * For example, 0xfd < 0x04 because the RHS value is assumed to 
 * have just wrapped around.
 */
int compareSeqWrap(uint8_t a, uint8_t b);

/**
 * Converts the CODEC letter used in the CODEC_PREFS IE to a 64-bit CODEC mask.
 *
 * IMPORTANT: The letter is NOT the bit position of the CODEC. It is a 1-based
 * index (offset from 'A') into Asterisk's iax2_supported_formats[] table
 * (channels/iax2/codec_pref.c), whose order differs from the bitfield
 * order (ex: SLIN16 is 'P', ILBC is 'M').
 *
 * @returns The CODEC mask, or zero on fail (or if the letter is reserved
 * or names a non-audio format).
 */
uint64_t codecLetterToMask(char letter);

/**
 * The inverse of codecLetterToMask().
 * @returns The letter, or 0 if the CODEC has no letter.
 */
char codecMaskToLetter(uint64_t mask);

/**
 * Builds a CODEC_PREFS string for the supported CODECs in our
 * preference order.
 * @returns The length of the string written (null-terminated).
 */
unsigned makeCodecPrefString(char* buf, unsigned bufCapacity);

/**
 * Converts a single CODEC to the value that goes in the one-byte
 * subclass of a full VOICE frame. Per Asterisk/RFC 5456 Section 8.1.1,
 * values >= 0x80 are sent as 0x80 | log2(codec), so any of the 64 bits
 * can be represented (ex: OPUS, bit 34, is 0xa2).
 */
uint8_t compressCodecSubclass(uint64_t codec);

/**
 * The inverse of compressCodecSubclass(). The 0xff value (Asterisk's
 * "compressed -1") is returned as 0.
 */
uint64_t uncompressCodecSubclass(uint8_t subclass);

/**
 * Takes the string that is returned in the CODEC_PREF information element (0x2b)
 * and parses it into a list of 64-bit CODEC masks in order of the expressed
 * preference.
 * @param prefList A null-terminated string of characters that represent the 
 * CODECs ("A offset").
 * @param codecs The array where the result will be written
 * @param codecsCapacity The space available in codecs.
 * @param legacyAmpersand Set to true if the peer is a pre-2026-11 Ampersand
 *   node, which used 'B' + bit position instead of the Asterisk table.
 * @returns The number of CODECs in the resulting list.
 */
unsigned parseCodecPref(const char* prefList, uint64_t* codecs, unsigned codecsCapacity,
    bool legacyAmpersand = false);

/**
 * Detects a pre-2026-11 Ampersand peer. Those nodes put an incorrect 
 * encoding in the 64-bit CAPABILITY2/FORMAT2 IEs. Asterisk (and fixed 
 * Ampersand nodes) always send a 64-bit value whose lower 32 bits match
 * the 32-bit IE, so a mismatch identifies the legacy encoding. (Legacy
 * nodes never set the upper 32 bits, so only the lower half is compared.)
 */
bool isLegacyAmpersandWideCodec(uint32_t narrow, uint64_t wide);

/**
 * Decides which version of a CODEC IE pair (ex: FORMAT and FORMAT2) to 
 * believe. The 64-bit version is used when it is present and its lower 
 * 32 bits agree with the 32-bit version, since only it can carry CODECs 
 * above bit 31 (ex: OPUS). If they disagree the peer is a pre-2026-11 
 * Ampersand node with a bad 64-bit encoding, so the 32-bit version is 
 * used. If only one version is present it is used.
 * @param legacyAmpersand Optional, set to true if the two versions disagreed.
 * @returns true if either version was present.
 */
bool resolveCodecIEs(bool haveNarrow, uint32_t narrow, bool haveWide, uint64_t wide,
    uint64_t* codecs, bool* legacyAmpersand = 0);

/**
 * Makes a decision about the CODEC that should be used for the call based 
 * on capabilities and preferences. The caller's preferences have priority.
 * @param callerCapability A mask with 1s for all the CODECs supported by the 
 * caller.
 * @param callerDesire A single CODEC that the caller would prefer.
 * @param calleeCapability A mask with 1s for all the CODECs supported by the 
 * callee.
 * @returns The CODEC that should be assigned, or zero if there was no assignment
 * possible.
 */
uint64_t assignCodec(uint64_t callerCapability, 
    uint64_t callerDesire,
    const uint64_t* callerPrefs, unsigned callerPrefsLen,
    uint64_t calleeCapability,
    const uint64_t* calleePrefs, unsigned calleePrefsLen);

/**
 * Provides the "wide" representation of the CODEC (version byte 0
 * followed by the 64-bit bitfield in network byte order).
 * @param buf Must be a 9-byte buffer.
 */
void fillCodecWide(uint64_t codecs, char* buf);

/**
 * Parses the "wide" CODEC representation (CAPABILITY2/FORMAT2 IEs).
 * All 64 bits are returned.
 * @returns true if the buffer was a valid version 0 representation.
 */
bool parseCodecWide(const uint8_t* buf, unsigned len, uint64_t* codecs);

/**
 * Parses the CALLING_NAME sent by an app using AllStarLink App Authentication
 * (ASL002). The format is TOKEN/CALLSIGN. A legacy WebTransceiver client 
 * sends only the TOKEN. The callsign is normalized to upper case.
 *
 * The callsign is restricted to [A-Za-z0-9]. The token may be any 
 * printable ASCII other than '/' (legacy WebTransceiver tokens come from 
 * the account's password hash), so it MUST be URL-escaped before use.
 *
 * @returns true if the value is well-formed.
 */
bool parseAppAuthCallingName(const char* callingName, 
    char* token, unsigned tokenCapacity,
    char* callsign, unsigned callsignCapacity);

/**
 * Interprets the body returned by the ASL API appauth/validate endpoint
 * using the same rules as the ASL3 [allstar-public] dialplan: the response 
 * must start with OHYES, followed by the callsign, which must match the 
 * callsign that was presented (case-insensitive) unless none was presented.
 *
 * @param validatedCallsign Receives the (upper case) callsign on success.
 * @returns true if the caller is validated.
 */
bool interpretAppAuthResponse(const char* response, const char* presentedCallsign,
    char* validatedCallsign, unsigned validatedCallsignCapacity);

/**
 * A structure that holds the result of a parse of an IAX URL
 */
struct IAXURIParameters {
    bool valid;
    char username[16];
    char hostname[64];
    int port;
    char number[16];
    char password[32];
};

/**
 * A utility function that parses an IAX URI.
 * 
 * Format is: 
 *
 * iax:[username@]hostname[:udp_port]/node_number,iax_password
 * 
 * The port, if omitted, is considered to be the same as the default, 4569.
 *
 * All URI components, except the username field, are case insensitive, and MUST be normalized 
 * to lower case as per Section 6.2.2.1 of [RFC3986].
 *
 */
IAXURIParameters parseIAXURI(const char* uri);

}
