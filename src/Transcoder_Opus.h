/**
 * Copyright (C) 2026, Ampersand project contributors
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

#include "Transcoder.h"

// Forward declarations so that users of this header don't need libopus
// on the include path.
struct OpusEncoder;
struct OpusDecoder;

namespace kc1fsz {

/**
 * Opus (RFC 6716) with a 48 kHz mono PCM side. One 20ms block is 960 PCM
 * samples <-> one Opus packet of variable size. This matches what Asterisk's
 * codec_opus puts on the wire for IAX2: one raw Opus packet per voice frame,
 * no RTP/Ogg framing.
 *
 * The libopus states are created on first use so that idle calls don't
 * carry them. Encoder and decoder are independent.
 */
class Transcoder_Opus : public Transcoder {
public:

    static const unsigned SAMPLE_RATE = 48000;
    static const unsigned BLOCK_SIZE = SAMPLE_RATE / 50;
    static const int DEFAULT_BITRATE = 64000;
    // libopus's own default for a new encoder, set explicitly so every
    // libopus version behaves the same
    static const int DEFAULT_COMPLEXITY = 9;

    /**
     * Process-wide settings for encoders created from now on.
     * Bitrate is clamped to 6000-510000 bps, complexity to 0-10.
     */
    static void setDefaults(int bitrate, int complexity);
    static int getDefaultBitrate();
    static int getDefaultComplexity();

    /**
     * Reads AMP_OPUS_BITRATE (bps, or kbps if under 1000) and
     * AMP_OPUS_COMPLEXITY (0-10) into the process-wide defaults. Anything
     * not set keeps its default. Returns false (with err) if a value is
     * set but isn't a number; the defaults are left alone then.
     */
    static bool configureFromEnv(std::string& err);

    Transcoder_Opus();
    ~Transcoder_Opus();
    Transcoder_Opus(const Transcoder_Opus&) = delete;
    Transcoder_Opus& operator=(const Transcoder_Opus&) = delete;

    /**
     * Takes effect on the next encode. Clamped to 6k-510k by libopus.
     */
    void setBitrate(int bps);
    int getBitrate() const { return _bitrate; }

    /**
     * 0 (fastest) to 10 (best). Takes effect on the next encode.
     */
    void setComplexity(int c);
    int getComplexity() const { return _complexity; }

    /**
     * Decodes one packet. destLen must be BLOCK_SIZE. On failure the
     * output is filled with silence.
     */
    virtual bool decode(const uint8_t* source, unsigned sourceLen,
        int16_t* dest, unsigned destLen);

    /**
     * Generates a block of concealment audio for a missing packet, using
     * the decoder's state. destLen must be BLOCK_SIZE. On failure the
     * output is filled with silence.
     */
    bool conceal(int16_t* dest, unsigned destLen);

    /**
     * Recovers a lost packet from the packet that FOLLOWS it, using Opus's
     * in-band forward error correction (the encoder puts a low bit-rate copy 
     * of the previous frame in each packet). The next packet is not consumed:
     * decode() it normally afterwards. If the next packet has no FEC data,
     * libopus conceals the loss instead (same as conceal()).
     *
     * @param next The packet after the lost one. Null (or empty) is the same
     *   as conceal().
     */
    bool decodeLost(const uint8_t* next, unsigned nextLen, 
        int16_t* dest, unsigned destLen);

    /**
     * Prefer encodeFrame(), since Opus packets vary in size. This returns
     * false if the packet doesn't exactly fill destLen.
     */
    virtual bool encode(const int16_t* source, unsigned sourceLen,
        uint8_t* dest, unsigned destLen);

    virtual unsigned encodeFrame(const int16_t* sourcePCM, unsigned sourceLen,
        uint8_t* dest, unsigned destCapacity);

    virtual void reset();

private:

    bool _makeEncoder();
    bool _makeDecoder();
    void _destroy();

    int _bitrate;
    int _complexity;
    OpusEncoder* _enc = nullptr;
    OpusDecoder* _dec = nullptr;
};

}
