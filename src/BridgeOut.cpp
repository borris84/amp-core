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
#include <cassert>
#include <iostream>
#include <cstring>

#include "kc1fsz-tools/Log.h"

#include "Message.h"
#include "BridgeOut.h"

// The definition of "recent"
#define RECENT_TIMEOUT_MS (2000)

using namespace std;

namespace kc1fsz {

void BridgeOut::setCodec(CODECType codecType) {
    _codecType = codecType;
    unsigned rate = codecSampleRate(_codecType);
    if (rate == 0)
        assert(false);
    _resampler.setRates(48000, rate);
}

bool BridgeOut::isActiveRecently() const {
    return _clock->isInWindow(_lastActivityMs, RECENT_TIMEOUT_MS);
}

void BridgeOut::consume(const Message& frame) {

    if (frame.getType() == Message::Type::AUDIO) {

        // The start of a transmission: what the resampler's filter and the 
        // adaptive encoders still have of the last one would be sent at the 
        // start of this one (a click).
        const uint64_t now = _clock->timeMs();
        if (_lastActivityMs == 0 || now > _lastActivityMs + 2 * BLOCK_PERIOD_MS) {
            _resampler.reset();
            if (_limiter)
                _limiter->reset();
            _transcoder1e.reset();
            _transcoder1f.reset();
            // (Opus holds back the last 6.5 ms)
            _transcoder1g.reset();
            _transcoder1h.reset();
        }
        _lastActivityMs = now;

        // This is the existing path
        if (frame.getFormat() == CODECType::IAX2_CODEC_SLIN_48K) {
            
            assert(frame.size() == BLOCK_SIZE_48K * 2);
    
            if (_codecType == CODECType::IAX2_CODEC_G711_ULAW ||
                _codecType == CODECType::IAX2_CODEC_G726_AAL2 ||
                _codecType == CODECType::IAX2_CODEC_GSM_FULL ||
                _codecType == CODECType::IAX2_CODEC_SLIN_16K ||
                _codecType == CODECType::IAX2_CODEC_G722 ||
                _codecType == CODECType::IAX2_CODEC_SLIN_8K) {             
                
                Transcoder* t1 = 0;
                unsigned codeSize = maxVoiceFrameSize(_codecType);
                unsigned blockSize = codecBlockSize(_codecType);
                if (_codecType == CODECType::IAX2_CODEC_G711_ULAW) 
                    t1 = &_transcoder1a;
                else if (_codecType == CODECType::IAX2_CODEC_SLIN_16K)
                    t1 = &_transcoder1c;
                else if (_codecType == CODECType::IAX2_CODEC_SLIN_8K)
                    t1 = &_transcoder1d;
                else if (_codecType == CODECType::IAX2_CODEC_G726_AAL2)
                    t1 = &_transcoder1e;
                else if (_codecType == CODECType::IAX2_CODEC_GSM_FULL)
                    t1 = &_transcoder1h;
                else if (_codecType == CODECType::IAX2_CODEC_G722)
                    t1 = &_transcoder1f;
                else 
                    assert(false);

                // Make PCM data
                int16_t pcm48k[BLOCK_SIZE_48K];
                _transcoder0.decode(frame.body(), frame.size(), pcm48k, BLOCK_SIZE_48K);

                // Resample PCM data 
                // NOTE: MAKE THIS LARGE ENOUGH
                int16_t pcm_low[BLOCK_SIZE_8K * 2];
                _resampler.resample(pcm48k, BLOCK_SIZE_48K, pcm_low, blockSize);
                _limit(pcm_low, blockSize, blockSize * (1000 / BLOCK_PERIOD_MS));

                // Big enough for any format
                uint8_t code[MAX_VOICE_FRAME_SIZE];
                assert(codeSize <= sizeof(code));
                // For a variable-size CODEC the actual size is returned
                const unsigned codeLen = t1->encodeFrame(pcm_low, blockSize, code, codeSize);
                if (codeLen == 0) {
                    _log->error("Voice encode failed");
                    return;
                }
                
                // Times are passed right through
                MessageWrapper outFrame(Message::Type::AUDIO, _codecType,
                    codeLen, code, frame.getOrigMs(), frame.getRxMs());
                outFrame.setSource(frame.getSourceBusId(), frame.getSourceCallId());
                outFrame.setDest(frame.getDestBusId(), frame.getDestCallId());

                _sink(outFrame);
            }
            else if (_codecType == CODECType::IAX2_CODEC_OPUS) {
                // Opus works at 48K, so no resampling
                int16_t pcm48k[BLOCK_SIZE_48K];
                _transcoder0.decode(frame.body(), frame.size(), pcm48k, BLOCK_SIZE_48K);
                _limit(pcm48k, BLOCK_SIZE_48K, 48000);
                _sendOpus(pcm48k, frame);
            }
            else if (_codecType == CODECType::IAX2_CODEC_SLIN_48K) {
                // No support for interpolation
                if (frame.getType() == Message::Type::AUDIO) {
                    // No conversion needed
                    _sink(frame);
                }
                else
                    assert(false);
            }
            else {
                assert(false);
            }
        }
        // NEW OPTIMIZED PATH
        else if (frame.getFormat() == CODECType::IAX2_CODEC_PCM_48K) {

            assert(frame.size() == BLOCK_SIZE_48K * 2);
    
            if (_codecType == CODECType::IAX2_CODEC_G711_ULAW ||
                _codecType == CODECType::IAX2_CODEC_G726_AAL2 ||
                _codecType == CODECType::IAX2_CODEC_GSM_FULL ||
                _codecType == CODECType::IAX2_CODEC_SLIN_16K ||
                _codecType == CODECType::IAX2_CODEC_G722 ||
                _codecType == CODECType::IAX2_CODEC_SLIN_8K) {             
                
                Transcoder* t1 = 0;
                unsigned codeSize = maxVoiceFrameSize(_codecType);
                unsigned blockSize = codecBlockSize(_codecType);
                if (_codecType == CODECType::IAX2_CODEC_G711_ULAW) 
                    t1 = &_transcoder1a;
                else if (_codecType == CODECType::IAX2_CODEC_SLIN_16K)
                    t1 = &_transcoder1c;
                else if (_codecType == CODECType::IAX2_CODEC_SLIN_8K)
                    t1 = &_transcoder1d;
                else if (_codecType == CODECType::IAX2_CODEC_G726_AAL2)
                    t1 = &_transcoder1e;
                else if (_codecType == CODECType::IAX2_CODEC_GSM_FULL)
                    t1 = &_transcoder1h;
                else if (_codecType == CODECType::IAX2_CODEC_G722)
                    t1 = &_transcoder1f;
                else 
                    assert(false);

                // Resample PCM data 
                // NOTE: MAKE THIS LARGE ENOUGH
                int16_t pcm_low[BLOCK_SIZE_8K * 2];
                _resampler.resample((const int16_t*)frame.body(), BLOCK_SIZE_48K, 
                    pcm_low, blockSize);
                _limit(pcm_low, blockSize, blockSize * (1000 / BLOCK_PERIOD_MS));

                // Big enough for any format
                uint8_t code[MAX_VOICE_FRAME_SIZE];
                assert(codeSize <= sizeof(code));
                // For a variable-size CODEC the actual size is returned
                const unsigned codeLen = t1->encodeFrame(pcm_low, blockSize, code, codeSize);
                if (codeLen == 0) {
                    _log->error("Voice encode failed");
                    return;
                }
                
                // Times are passed right through
                MessageWrapper outFrame(Message::Type::AUDIO, _codecType,
                    codeLen, code, frame.getOrigMs(), frame.getRxMs());
                outFrame.setSource(frame.getSourceBusId(), frame.getSourceCallId());
                outFrame.setDest(frame.getDestBusId(), frame.getDestCallId());

                _sink(outFrame);
            }
            else if (_codecType == CODECType::IAX2_CODEC_OPUS) {
                // Opus works at 48K, so no resampling
                int16_t pcm48k[BLOCK_SIZE_48K];
                memcpy(pcm48k, frame.body(), sizeof(pcm48k));
                _limit(pcm48k, BLOCK_SIZE_48K, 48000);
                _sendOpus(pcm48k, frame);
            }
            else if (_codecType == CODECType::IAX2_CODEC_SLIN_48K) {
                // No support for interpolation
                if (frame.getType() == Message::Type::AUDIO) {
                    // Native PCM -> little-endian SLIN_48K
                    uint8_t slin48k[BLOCK_SIZE_48K * 2];
                    int16_t pcm48k[BLOCK_SIZE_48K];
                    memcpy(pcm48k, frame.body(), sizeof(pcm48k));
                    _limit(pcm48k, BLOCK_SIZE_48K, 48000);
                    _transcoder0.encode(pcm48k, BLOCK_SIZE_48K, 
                        slin48k, sizeof(slin48k));
                    MessageWrapper outFrame(Message::Type::AUDIO, _codecType,
                        sizeof(slin48k), slin48k, frame.getOrigMs(), frame.getRxMs());
                    outFrame.setSource(frame.getSourceBusId(), frame.getSourceCallId());
                    outFrame.setDest(frame.getDestBusId(), frame.getDestCallId());
                    _sink(outFrame);
                }
                else
                    assert(false);
            }
            else if (_codecType == CODECType::IAX2_CODEC_PCM_48K) {
                // No support for interpolation
                if (frame.getType() == Message::Type::AUDIO) {                    
                    // No conversion needed
                    _sink(frame);
                }
                else
                    assert(false);
            }
            else {
                assert(false);
            }
        }
        else {
            assert(false);
        }
    }
    else {
        // Non-audio frames passed through
        _sink(frame);
    }
}

void BridgeOut::_sendOpus(const int16_t* pcm48k, const Message& frame) {
    uint8_t code[MAX_OPUS_FRAME_SIZE];
    const unsigned codeLen = _transcoder1g.encodeFrame(pcm48k, BLOCK_SIZE_48K, 
        code, sizeof(code));
    if (codeLen == 0) {
        _log->error("Opus encode failed");
        return;
    }
    // Times are passed right through
    MessageWrapper outFrame(Message::Type::AUDIO, _codecType,
        codeLen, code, frame.getOrigMs(), frame.getRxMs());
    outFrame.setSource(frame.getSourceBusId(), frame.getSourceCallId());
    outFrame.setDest(frame.getDestBusId(), frame.getDestCallId());
    _sink(outFrame);
}

}
