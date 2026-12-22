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

#include <functional>

#include "amp/Ampersand.h"
#include "amp/Resampler.h"

#include "IAX2Util.h"
#include "MessageConsumer.h"
#include "Transcoder_G711_ULAW.h"
#include "Transcoder_SLIN_48K.h"
#include "Transcoder_SLIN_16K.h"
#include "Transcoder_SLIN_8K.h"
#include "Transcoder_G726.h"
#include "Transcoder_GSM.h"
#include "Transcoder_G722.h"
#include "Transcoder_Opus.h"
#include "BrickWallLimiter.h"
#include <memory>

namespace kc1fsz {

class Log;
class Clock;

// #### TODO: CLEANUP NAMESPACE

/**
 * Transcodes from internal SLIN_48K to whatever CODEC is needed for 
 * external communications.
 */
class BridgeOut : public MessageConsumer {
public:

    void setSink(std::function<void(const Message& msg)> sink) { _sink = sink; }

    void setCodec(CODECType codecType);

    /**
     * A brick wall limiter on the audio at the CODEC's own rate, with a 2 ms 
     * look-ahead (the audio is that much later): no sample goes over ceilingDb 
     * (dBFS, peak). Used for EchoLink (AMP_ECHOLINK_LIMITER).
     */
    void setLimiter(bool on, float ceilingDb = -5.0f) {
        if (on != _limiterOn || ceilingDb != _limiterDb)
            _limiter.reset();
        _limiterOn = on; _limiterDb = ceilingDb;
    }
    bool isLimiterOn() const { return _limiterOn; }

    void init(Log* log, Clock* clock) { 
        _log = log; 
        _clock = clock; 
    }

    void reset() { 
        _codecType = CODECType::IAX2_CODEC_UNKNOWN;
        _transcoder0.reset(); 
        _transcoder1a.reset(); 
        _transcoder1c.reset(); 
        _transcoder1d.reset(); 
        _transcoder1e.reset(); 
        _transcoder1h.reset();
        _transcoder1f.reset(); 
        _transcoder1g.reset(); 
        _resampler.reset(); 
        _lastActivityMs = 0;
    }

    virtual void consume(const Message& frame);

    bool isActiveRecently() const;

private:

    // setLimiter(): made at the CODEC's rate when it is first needed
    bool _limiterOn = false;
    float _limiterDb = -5.0f;
    unsigned _limiterRate = 0;
    std::unique_ptr<kc1fsz::amp::BrickWallLimiter> _limiter;
    void _limit(int16_t* pcm, unsigned n, unsigned rate) {
        if (!_limiterOn)
            return;
        if (!_limiter || _limiterRate != rate) {
            _limiter = std::make_unique<kc1fsz::amp::BrickWallLimiter>(1, _limiterDb, 100.0f, rate, rate / 500);
            _limiterRate = rate;
        }
        _limiter->process(pcm, n);
    }

    void _sendOpus(const int16_t* pcm48k, const Message& frame);

    Log* _log; 
    Clock* _clock;

    CODECType _codecType = CODECType::IAX2_CODEC_UNKNOWN;
    std::function<void(const Message& msg)> _sink = nullptr;
    Transcoder_SLIN_48K _transcoder0;
    Transcoder_G711_ULAW _transcoder1a;
    Transcoder_SLIN_16K _transcoder1c;
    Transcoder_SLIN_8K _transcoder1d;
    Transcoder_G726 _transcoder1e;
    Transcoder_GSM _transcoder1h;
    Transcoder_G722 _transcoder1f;
    Transcoder_Opus _transcoder1g;
    amp::Resampler _resampler;
    uint64_t _lastActivityMs = 0;
};

}
