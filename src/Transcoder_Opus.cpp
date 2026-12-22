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
#include <atomic>
#include <cstdlib>
#include <opus/opus.h>

#include "Transcoder_Opus.h"

namespace kc1fsz {

// Asterisk's codec_opus default. Lets the receiver recover a lost packet
// from the next one (SILK/hybrid modes).
static const int EXPECTED_LOSS_PERCENT = 5;

static void silence(int16_t* dest, unsigned destLen) {
    for (unsigned i = 0; i < destLen; i++)
        dest[i] = 0;
}

static std::atomic<int> defaultBitrate(Transcoder_Opus::DEFAULT_BITRATE);
static std::atomic<int> defaultComplexity(Transcoder_Opus::DEFAULT_COMPLEXITY);

static int clampBitrate(int bps) {
    return bps < 6000 ? 6000 : (bps > 510000 ? 510000 : bps);
}

static int clampComplexity(int c) {
    return c < 0 ? 0 : (c > 10 ? 10 : c);
}

void Transcoder_Opus::setDefaults(int bitrate, int complexity) {
    defaultBitrate = clampBitrate(bitrate);
    defaultComplexity = clampComplexity(complexity);
}

int Transcoder_Opus::getDefaultBitrate() { return defaultBitrate; }

int Transcoder_Opus::getDefaultComplexity() { return defaultComplexity; }

// A whole number, or false
static bool parseInt(const char* s, int& out) {
    if (!s)
        return false;
    char* end = nullptr;
    const long v = strtol(s, &end, 10);
    while (end && (*end == ' ' || *end == '\t'))
        end++;
    if (end == s || !end || *end != 0)
        return false;
    out = (int)v;
    return true;
}

bool Transcoder_Opus::configureFromEnv(std::string& err) {
    int bitrate = getDefaultBitrate(), complexity = getDefaultComplexity();
    const char* b = getenv("AMP_OPUS_BITRATE");
    if (b && b[0]) {
        if (!parseInt(b, bitrate) || bitrate <= 0) {
            err = std::string("AMP_OPUS_BITRATE isn't a number: ") + b;
            return false;
        }
        // 64 means 64 kbps
        if (bitrate < 1000)
            bitrate *= 1000;
    }
    const char* c = getenv("AMP_OPUS_COMPLEXITY");
    if (c && c[0]) {
        if (!parseInt(c, complexity)) {
            err = std::string("AMP_OPUS_COMPLEXITY isn't a number: ") + c;
            return false;
        }
    }
    setDefaults(bitrate, complexity);
    return true;
}

Transcoder_Opus::Transcoder_Opus() 
:   _bitrate(defaultBitrate),
    _complexity(defaultComplexity) {
}

Transcoder_Opus::~Transcoder_Opus() {
    _destroy();
}

void Transcoder_Opus::_destroy() {
    if (_enc)
        opus_encoder_destroy(_enc);
    if (_dec)
        opus_decoder_destroy(_dec);
    _enc = nullptr;
    _dec = nullptr;
}

void Transcoder_Opus::reset() {
    // Keep the allocations, just start a fresh stream
    if (_enc)
        opus_encoder_ctl(_enc, OPUS_RESET_STATE);
    if (_dec)
        opus_decoder_ctl(_dec, OPUS_RESET_STATE);
}

void Transcoder_Opus::setBitrate(int bps) {
    _bitrate = bps;
    if (_enc)
        opus_encoder_ctl(_enc, OPUS_SET_BITRATE(_bitrate));
}

void Transcoder_Opus::setComplexity(int c) {
    _complexity = clampComplexity(c);
    if (_enc)
        opus_encoder_ctl(_enc, OPUS_SET_COMPLEXITY(_complexity));
}

bool Transcoder_Opus::_makeEncoder() {
    if (_enc)
        return true;
    int err = 0;
    _enc = opus_encoder_create(SAMPLE_RATE, 1, OPUS_APPLICATION_VOIP, &err);
    if (err != OPUS_OK || !_enc) {
        _enc = nullptr;
        return false;
    }
    opus_encoder_ctl(_enc, OPUS_SET_BITRATE(_bitrate));
    opus_encoder_ctl(_enc, OPUS_SET_COMPLEXITY(_complexity));
    opus_encoder_ctl(_enc, OPUS_SET_SIGNAL(OPUS_SIGNAL_VOICE));
    opus_encoder_ctl(_enc, OPUS_SET_MAX_BANDWIDTH(OPUS_BANDWIDTH_FULLBAND));
    opus_encoder_ctl(_enc, OPUS_SET_INBAND_FEC(1));
    opus_encoder_ctl(_enc, OPUS_SET_PACKET_LOSS_PERC(EXPECTED_LOSS_PERCENT));
    // DTX would send tiny packets during silence; peers expect a frame
    // every 20ms while keyed.
    opus_encoder_ctl(_enc, OPUS_SET_DTX(0));
    return true;
}

bool Transcoder_Opus::_makeDecoder() {
    if (_dec)
        return true;
    int err = 0;
    _dec = opus_decoder_create(SAMPLE_RATE, 1, &err);
    if (err != OPUS_OK || !_dec) {
        _dec = nullptr;
        return false;
    }
    return true;
}

bool Transcoder_Opus::decode(const uint8_t* source, unsigned sourceLen,
    int16_t* destPCM, unsigned destLen) {
    if (destLen != BLOCK_SIZE || sourceLen == 0 || !_makeDecoder()) {
        silence(destPCM, destLen);
        return false;
    }
    // A packet longer than 20ms would overflow the block and fails here
    int n = opus_decode(_dec, source, (opus_int32)sourceLen, destPCM,
        (int)destLen, 0);
    if (n != (int)destLen) {
        silence(destPCM, destLen);
        return false;
    }
    return true;
}

bool Transcoder_Opus::conceal(int16_t* destPCM, unsigned destLen) {
    if (destLen != BLOCK_SIZE || !_makeDecoder()) {
        silence(destPCM, destLen);
        return false;
    }
    int n = opus_decode(_dec, nullptr, 0, destPCM, (int)destLen, 0);
    if (n != (int)destLen) {
        silence(destPCM, destLen);
        return false;
    }
    return true;
}

bool Transcoder_Opus::decodeLost(const uint8_t* next, unsigned nextLen,
    int16_t* destPCM, unsigned destLen) {
    if (next == nullptr || nextLen == 0)
        return conceal(destPCM, destLen);
    if (destLen != BLOCK_SIZE || !_makeDecoder()) {
        silence(destPCM, destLen);
        return false;
    }
    int n = opus_decode(_dec, next, (opus_int32)nextLen, destPCM, (int)destLen, 1);
    if (n != (int)destLen) {
        silence(destPCM, destLen);
        return false;
    }
    return true;
}

unsigned Transcoder_Opus::encodeFrame(const int16_t* sourcePCM, unsigned sourceLen,
    uint8_t* dest, unsigned destCapacity) {
    if (sourceLen != BLOCK_SIZE || destCapacity == 0 || !_makeEncoder())
        return 0;
    opus_int32 n = opus_encode(_enc, sourcePCM, (int)sourceLen, dest,
        (opus_int32)destCapacity);
    return n > 0 ? (unsigned)n : 0;
}

bool Transcoder_Opus::encode(const int16_t* sourcePCM, unsigned sourceLen,
    uint8_t* dest, unsigned destLen) {
    return encodeFrame(sourcePCM, sourceLen, dest, destLen) == destLen;
}

}
