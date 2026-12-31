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

#include "Message.h"
#include "BridgeIn.h"

// How long after the last audio packet until we decide the link is 
// inactive.
#define ACTIVE_TIMEOUT_MS (100)
// The definition of "recent"
#define RECENT_TIMEOUT_MS (2000)
// The amount of time after an unkey that we supress interpolation in order to 
// avoid ringing.
// #### TODO: MAKE THIS SMARTER
#define UNKEY_WINDOW_MS (500)

namespace kc1fsz {

    namespace amp {

BridgeIn::BridgeIn() {
    // Kerchunk filter just passes through
    _kerchunkFilter.setSink(
        [this](const Message& frame) { _trimPass(frame); }
    );
    _dtmfResampler.setRates(48000, 8000);
}

void BridgeIn::setCodec(CODECType codecType) {
    _codecType = codecType;
    unsigned rate = codecSampleRate(_codecType);
    if (rate == 0)
        assert(false);
    _resampler.setRates(rate, 48000);
    if (rate == 8000)
        _plc.setSampleRate(8000);
    else if (rate == 16000)
        _plc.setSampleRate(16000);
    else if (rate == 48000)
        // Used by SLIN_48K. Opus does its own concealment.
        _plc.setSampleRate(48000);
    else assert(false);
}

void BridgeIn::setJitterBufferInitialMargin(unsigned ms) {
    _jitBuf.setInitialMargin(ms);
}

bool BridgeIn::isActiveRecently() const {
    return _clock->isInWindow(_lastAudioMs, RECENT_TIMEOUT_MS);
}

void BridgeIn::consume(const Message& frame) {    

    if (frame.getType() == Message::Type::AUDIO) {

        _lastAudioMs = _clock->timeMs();

        // Look for leading edge of active status
        if (!_activeStatus) {
            _activeStatus = true;
            _lastActiveStatusChangedMs = _lastAudioMs;
        }

        _lastInOrigMs = frame.getOrigMs();

        // The first stop in the pipeline is the jitter buffer
        _jitBuf.consume(*_log, frame);
    }
    else if (frame.isSignal(Message::SignalType::RADIO_UNKEY)) {
        _lastUnkeyMs = _clock->timeMs();
        _unkeyPending = true;
        _unkeyOrigMs = _lastInOrigMs;
    }
    else {
        assert(false);
    }
}

// How long silence is kept after the last sound: from a station that has never
// unkeyed (it may be one that sends silence all the time), and from one that does 
// unkey (only so that nothing can hold everybody keyed forever)
#define SILENCE_NO_UNKEY_MS (5 * 1000)
#define SILENCE_MAX_MS (3 * 60 * 1000)
// Concealed blocks of silence are kept for this long after the last real one: 
// enough for lost frames, but not all of those made up after a station stops
#define SILENCE_CONCEAL_MS (100)
// When frames go straight on after an unkey, the decoder, the loss concealment and
// the resampler still give out the end of the sound before it for a moment
#define SETTLE_MS (100)

bool BridgeIn::_keepSilence(bool interpolated, uint64_t now) const {
    if (!_dropSilent)
        return true;
    if (!_heardSound)
        return false;
    if (interpolated && now > _lastGoodFrameMs + SILENCE_CONCEAL_MS)
        return false;
    return now <= _lastSoundMs + (_lastUnkeyMs == 0 ? SILENCE_NO_UNKEY_MS : SILENCE_MAX_MS);
}

/**
 * Every tick we ask the Jitter Buffer to emit whatever it has into a temporary
 * adaptor that will handle forwarding.
 */
void BridgeIn::audioRateTick(uint32_t tickMs) {

    _dtmfPassed = false;
    _jitBuf.playOut(*_log, _clock->time(), 
        [this](const MessageCarrier& msg, uint32_t) {
            _handleJitBufOut(msg);
        },
        [this](uint32_t origMs, uint32_t localMs, uint32_t) {
            // Need to make a message to represent the interpolate event. 
            // However, we supress this action if there has been a very 
            // recent unkey.
            if (_clock->isInWindow(_lastUnkeyMs, UNKEY_WINDOW_MS)) {
            }
            else {
                _log->info("Interpolate request");
                // #### TODO: NOTE: The source/destination aren't filled in. Does this matter?
                MessageEmpty msg(Message::Type::AUDIO_INTERPOLATE, 0, origMs, localMs);
                // If the very next frame is already here then a CODEC that 
                // can (Opus) will recover the lost frame from it. Like the 
                // jitter buffer itself, a frame belongs to the 20ms slot
                // that its timestamp falls in (not necessarily the start).
                // (AMP_DISABLE_OPUS_FEC is a test switch: the end-to-end tests 
                // build a hub without FEC to measure what it adds.)
#ifndef AMP_DISABLE_OPUS_FEC
                const MessageCarrier* next = _jitBuf.peekFirst();
#else
                const MessageCarrier* next = nullptr;
#endif
                if (next) {
                    const uint32_t d = next->getOrigMs() - origMs;
                    if (d >= BLOCK_PERIOD_MS && d < 2 * BLOCK_PERIOD_MS)
                        _fecNext = next;
                }
                _handleJitBufOut(msg);
                _fecNext = nullptr;
            }
        }
    );

    _dtmfTick();

    // Let the kerchunk filter contribute output if necessary
    _kerchunkFilter.audioRateTick(tickMs);

    _trimTick();

    // Look for trailing edge of active status
    if (_activeStatus && 
        _clock->isPastWindow(_lastAudioMs, ACTIVE_TIMEOUT_MS)) {
        _activeStatus = false;
        _lastActiveStatusChangedMs = _clock->timeMs();
    }
}

// With no unkey, a transmission that is muted for DTMF is over after this long without 
// audio. (Lost packets are shorter, and the rest of the digits would be heard after them.)
#define DTMF_END_MS (500)

void BridgeIn::setDtmfMute(bool on) {
    if (on == _dtmfMute)
        return;
    _dtmfMute = on;
    _dtmfMuted = false;
    _dtmfQueue.clear();
    _dtmfDetector.reset();
    _dtmfResampler.reset();
}

void BridgeIn::_dtmfStartMute(char digit) {
    _dtmfMuted = true;
    _dtmfQueue.clear();
    if (_dtmfMutedTap)
        _dtmfMutedTap(digit);
}

void BridgeIn::dtmfPressed(char digit) {
    if (!_dtmfMute || _dtmfMuted)
        return;
    const bool transmitting = _lastAudioMs > _lastUnkeyMs && 
        _clock->isInWindow(_lastAudioMs, DTMF_END_MS);
    // (or it has just stopped, and the end of it is still to come out)
    if (transmitting || (_unkeyPending && (!_jitBuf.empty() || !_dtmfQueue.empty())))
        _dtmfStartMute(digit);
}

void BridgeIn::setNoiseMute(unsigned periodMs, float minDb, unsigned clipMs) {
    if (periodMs == _noisePeriodMs && minDb == _noiseMinDb && clipMs == _noiseClipMs)
        return;
    _noisePeriodMs = periodMs;
    _noiseMinDb = minDb;
    _noiseClipMs = clipMs;
    _noiseMuted = false;
    _noiseRecent.clear();
    _noiseDetector.setLimits(periodMs, minDb);
}

void BridgeIn::_noisePass(const int16_t* pcm8k, const int16_t* pcm48k) {
    if (_noiseMuted) {
        // (the clip can be longer than it took to hear that it's noise)
        if (_noiseClip.size() < (size_t)_noiseClipMs * 48)
            _noiseClip.insert(_noiseClip.end(), pcm48k, pcm48k + BLOCK_SIZE_48K);
        return;
    }
    if (_noiseClipMs) {
        _noiseRecent.emplace_back(pcm48k, pcm48k + BLOCK_SIZE_48K);
        // (not what was before the noise)
        while (_noiseRecent.size() * BLOCK_PERIOD_MS > std::min(_noiseClipMs, _noisePeriodMs))
            _noiseRecent.pop_front();
    }
    const NoiseDetector::Kind kind = _noiseDetector.process(pcm8k);
    if (kind == NoiseDetector::Kind::NONE)
        return;
    _noiseMuted = true;
    _noiseClip.clear();
    for (const auto& f : _noiseRecent)
        _noiseClip.insert(_noiseClip.end(), f.begin(), f.end());
    _noiseRecent.clear();
    _dtmfQueue.clear();
    if (_noiseMutedTap)
        _noiseMutedTap(kind);
}

/** @returns True (and the caller is muted) if there is a digit in this block. */
bool BridgeIn::_dtmfHeard(const int16_t* pcm8k) {
    for (unsigned i = 0; i < BLOCK_SIZE_8K; i += DtmfMuteDetector::BLOCK)
        if (const char digit = _dtmfDetector.process(pcm8k + i)) {
            _dtmfStartMute(digit);
            return true;
        }
    return false;
}

void BridgeIn::_dtmfPass(const Message& frame) {
    if (!_dtmfMute) {
        _kerchunkFilter.consume(frame);
        return;
    }
    _dtmfPassed = true;
    _dtmfQueue.push_back(MessageCarrier(frame));
    while (_dtmfQueue.size() > DTMF_HOLD_FRAMES) {
        _kerchunkFilter.consume(_dtmfQueue.front());
        _dtmfQueue.pop_front();
    }
}

// Nothing came in this tick (the transmission is over, or there is a gap in it): what is 
// held goes on, one frame at a time. A digit can end there too.
void BridgeIn::_dtmfTick() {
    if (_dtmfPassed || _dtmfQueue.empty())
        return;
    static const int16_t silence[BLOCK_SIZE_8K] = { 0 };
    if (_dtmfHeard(silence))
        return;
    _kerchunkFilter.consume(_dtmfQueue.front());
    _dtmfQueue.pop_front();
}

// The squelch trim. A frame goes in the line and the oldest one comes out when it
// has the number of frames that the trim is. The frames that are left in the line when 
// the far end stops sending are the end of the transmission (the squelch tail) and 
// are never played.
void BridgeIn::_trimPass(const Message& frame) {
    _trimLastFrameMs = _clock->timeMs();
    if (!_trimInTransmission) {
        // The start of a transmission: this is when a new trim is picked up
        _trimInTransmission = true;
        _trimFrames = _trimFramesWanted;
    }
    if (_trimFrames == 0) {
        _sink(frame);
        return;
    }
    _trimQueue.push_back(MessageCarrier(frame));
    if (_trimQueue.size() > _trimFrames) {
        _sink(_trimQueue.front());
        _trimQueue.pop_front();
    }
}

// No frames for this long is the end of a transmission
#define TRIM_END_MS (100)

void BridgeIn::_trimTick() {
    if (_trimInTransmission && _clock->timeMs() > _trimLastFrameMs + TRIM_END_MS) {
        _trimQueue.clear();
        _trimInTransmission = false;
    }
}

/**
 * The start of a transmission (audio after a pause). The loss concealment holds back
 * the last 3.75 ms it was given (and after a loss it carries on the sound it was
 * making), the resampler's filter has the last ms of what came in, and some decoders
 * (G.722, G.726, GSM, Opus) adapt to the sound: left alone, the end of the last 
 * transmission would come out at the start of this one, a click. The pause is never
 * shorter than 40 ms (in a transmission a block comes out every 20 ms, a concealed
 * one if it is missing).
 */
void BridgeIn::_newTransmission() {
    _heardSound = false;
    _plc.reset();
    _resampler.reset();
    _transcoder0e.reset();
    _transcoder0f.reset();
    _transcoder0g.reset();
    _transcoder0h.reset();
    if (_limiter)
        _limiter->reset();
    _pickFilter();
}

/** The filters start over, or come or go if that has changed. */
void BridgeIn::_pickFilter() {
    if (!_filterWanted)
        _filter.reset();
    else if (!_filter)
        _filter = (*_filterWanted)();
    else
        _filter->reset();

    if (_emphasisWanted == EmphasisKind::NONE)
        _emphasis.reset();
    else if (!_emphasis || _emphasis->getKind() != _emphasisWanted)
        _emphasis = std::make_unique<EmphasisFilter>(_emphasisWanted);
    else
        _emphasis->reset();
}

/**
 * This function handles everything in the input flow *after* the jitter buffer. We will 
 * get a frame every tick and it will be either (a) normal voice (b) an interpolation 
 * request.
 * 
 * At this stage in the flow the frame is still encoded as it was received, so this
 * function will take care of PLC, transcoding, resampling, etc.
 */
void BridgeIn::_handleJitBufOut(const Message& frame) {

    if (frame.getType() == Message::Type::AUDIO ||
        frame.getType() == Message::Type::AUDIO_INTERPOLATE) {

        const uint64_t now = _clock->timeMs();
        if (frame.getType() == Message::Type::AUDIO &&
            (_lastDecodeMs == 0 || now > _lastDecodeMs + 2 * BLOCK_PERIOD_MS))
            _newTransmission();
        bool startsAnew = frame.getType() == Message::Type::AUDIO &&
            (_lastDecodeMs == 0 || now > _lastDecodeMs + DTMF_END_MS);
        _lastDecodeMs = now;

        const bool interpolated = frame.getType() == Message::Type::AUDIO_INTERPOLATE;
        if (!interpolated) {
            _lastGoodFrameMs = now;
            // The first frame that was sent after an unkey (with no pause)
            if (_unkeyPending && (int32_t)(frame.getOrigMs() - _unkeyOrigMs) > 0) {
                _unkeyPending = false;
                startsAnew = true;
                _heardSound = false;
                _settleUntilMs = now + SETTLE_MS;
                _pickFilter();
            }
        }
    
        if (startsAnew) {
            _dtmfMuted = false;
            _dtmfDetector.reset();
            _noiseMuted = false;
            _noiseRecent.clear();
            _noiseDetector.reset();
        }

        int16_t pcm2[BLOCK_SIZE_48K];

        // #### TODO: REORGANIZE TO ELIMINATE REPEATED CODE. EX:
        // #### ALLOW THE PLC TO DEAL WITH 48K SMOOTHLY TO ELIMINATE
        // #### THE SPECIAL CASE.

        if (_codecType == CODECType::IAX2_CODEC_G711_ULAW ||
            _codecType == CODECType::IAX2_CODEC_SLIN_8K ||
            _codecType == CODECType::IAX2_CODEC_G726_AAL2 ||
            _codecType == CODECType::IAX2_CODEC_GSM_FULL) {
            if (frame.getType() == Message::Type::AUDIO) {
                int16_t pcm1[BLOCK_SIZE_8K];
                Transcoder* tc = 0;
                if (_codecType == CODECType::IAX2_CODEC_G711_ULAW)
                    tc = &_transcoder0a;
                else if (_codecType == CODECType::IAX2_CODEC_SLIN_8K)
                    tc = &_transcoder0b;
                else if (_codecType == CODECType::IAX2_CODEC_G726_AAL2)
                    tc = &_transcoder0e;
                else if (_codecType == CODECType::IAX2_CODEC_GSM_FULL)
                    tc = &_transcoder0h;
                else 
                    assert(false);
                // Transcode
                tc->decode(frame.body(), frame.size(), pcm1, codecBlockSize(_codecType));            
                // Pass audio through the PLC mechanism. 
                // PLC operates on 10ms blocks so there are two calls
                _plc.goodFrame(pcm1, pcm2, BLOCK_SIZE_8K / 2);
                _plc.goodFrame(pcm1 + BLOCK_SIZE_8K / 2, pcm2 + BLOCK_SIZE_8K / 2, 
                    BLOCK_SIZE_8K / 2);
            } else {
                // Ask PLC to fill in the missing frame (in two 10ms sections).  
                // PLC operates on 10ms blocks so there are two calls
                _plc.badFrame(pcm2, BLOCK_SIZE_8K / 2);
                _plc.badFrame(pcm2 + BLOCK_SIZE_8K / 2, BLOCK_SIZE_8K / 2);
            }
        }
        else if (_codecType == CODECType::IAX2_CODEC_SLIN_16K ||
                 _codecType == CODECType::IAX2_CODEC_G722) {
            if (frame.getType() == Message::Type::AUDIO) {
                int16_t pcm1[BLOCK_SIZE_16K];
                Transcoder* tc = (_codecType == CODECType::IAX2_CODEC_G722) ? 
                    (Transcoder*)&_transcoder0f : (Transcoder*)&_transcoder0c;
                // Transcode
                tc->decode(frame.body(), frame.size(), 
                    pcm1, codecBlockSize(_codecType));            
                // Pass audio through the PLC mechanism
                // PLC operates on 10ms blocks so there are two calls
                _plc.goodFrame(pcm1, pcm2, BLOCK_SIZE_16K / 2);
                _plc.goodFrame(pcm1 + BLOCK_SIZE_16K / 2, pcm2 + BLOCK_SIZE_16K / 2, 
                    BLOCK_SIZE_16K / 2);
            } else {
                // Ask PLC to fill in the missing frame (in two 10ms sections).  
                // PLC operates on 10ms blocks so there are two calls
                _plc.badFrame(pcm2, BLOCK_SIZE_16K / 2);
                _plc.badFrame(pcm2 + BLOCK_SIZE_16K / 2, BLOCK_SIZE_16K / 2);
            }
        }
        else if (_codecType == CODECType::IAX2_CODEC_OPUS) {
            // Opus decodes straight to 48K and does its own concealment
            bool ok;
            if (frame.getType() == Message::Type::AUDIO)
                ok = _transcoder0g.decode(frame.body(), frame.size(), 
                    pcm2, BLOCK_SIZE_48K);
            else if (_fecNext != nullptr)
                // Recover the lost frame from the one after it
                ok = _transcoder0g.decodeLost(_fecNext->body(), _fecNext->size(), 
                    pcm2, BLOCK_SIZE_48K);
            else 
                ok = _transcoder0g.conceal(pcm2, BLOCK_SIZE_48K);
            if (!ok)
                _log->error("Opus decode failed (%u bytes)", 
                    frame.getType() == Message::Type::AUDIO ? frame.size() : 0);
        }
        else if (_codecType == CODECType::IAX2_CODEC_SLIN_48K) {
            if (frame.getType() == Message::Type::AUDIO) {
                int16_t pcm1[BLOCK_SIZE_48K];
                // Transcode
                _transcoder0d.decode(frame.body(), frame.size(), 
                    pcm1, codecBlockSize(_codecType));            
                // Pass audio through the PLC mechanism
                // PLC operates on 10ms blocks so there are two calls
                _plc.goodFrame(pcm1, pcm2, BLOCK_SIZE_48K / 2);
                _plc.goodFrame(pcm1 + BLOCK_SIZE_48K / 2, pcm2 + BLOCK_SIZE_48K / 2, 
                    BLOCK_SIZE_48K / 2);
            } else {
                // Ask PLC to fill in the missing frame (in two 10ms sections).  
                _plc.badFrame(pcm2, BLOCK_SIZE_48K / 2);
                _plc.badFrame(pcm2 + BLOCK_SIZE_48K / 2, BLOCK_SIZE_48K / 2);
            }
        }
        else if (_codecType == CODECType::IAX2_CODEC_PCM_48K) {
            if (frame.getType() == Message::Type::AUDIO) {
                assert(frame.size() == BLOCK_SIZE_48K * 2);
                // Nothing to transcode, already PCM
                const int16_t* src = (const int16_t*)frame.body();
                for (unsigned i = 0; i < BLOCK_SIZE_48K; i++)
                    pcm2[i] = src[i];
            } else {
                // There is no PLC at the moment, so we just create a frame 
                // of silence
                for (unsigned i = 0; i < BLOCK_SIZE_48K; i++)
                    pcm2[i] = 0;
            }
        }

        // The audio as it came from the CODEC, for the archive
        if (_nativeTap) {
            const unsigned n = codecBlockSize(_codecType);
            bool silent = true;
            for (unsigned i = 0; i < n && silent; i++)
                if (pcm2[i] != 0)
                    silent = false;
            _nativeTap(pcm2, n, n * (1000 / BLOCK_PERIOD_MS), silent);
        }

        // (after the archive: it keeps what the caller sent)
        {
            const unsigned n = codecBlockSize(_codecType);
            _limit(pcm2, n, n * (1000 / BLOCK_PERIOD_MS));
        }

        // Resample PCM data up to 48K
        int16_t pcm48k[BLOCK_SIZE_48K];
        _resampler.resample(pcm2, codecBlockSize(_codecType), 
            pcm48k, BLOCK_SIZE_48K);

        // Determine if this frame is silence 
        // #### TOOD: MOVE BEFORE RESAMPLING!
        bool isSilence = true;
        for (unsigned i = 0; i < BLOCK_SIZE_48K && isSilence; i++) 
            if (pcm48k[i] != 0)
                isSilence = false;

        // A completely silent frame is ignored if it isn't a pause in a 
        // transmission. This can happen for stations that sent continuous silent 
        // frames, like the ASL Telephone Portal.
        if (!isSilence) {
            // (what is left of the last transmission isn't sound in this one)
            if (now >= _settleUntilMs) {
                _heardSound = true;
                _lastSoundMs = now;
            }
        } else if (!_keepSilence(interpolated, now))
            return;

        if (_plainTap)
            _plainTap(pcm48k);

        if (_emphasis)
            _emphasis->process(pcm48k, BLOCK_SIZE_48K);

        // (before the noise reduction, which could change the tones)
        if (_dtmfMute || _noisePeriodMs) {
            int16_t pcm8k[BLOCK_SIZE_8K];
            _dtmfResampler.resample(pcm48k, BLOCK_SIZE_48K, pcm8k, BLOCK_SIZE_8K);
            if (_dtmfMute && (_dtmfMuted || _dtmfHeard(pcm8k)))
                return;
            if (_noisePeriodMs)
                _noisePass(pcm8k, pcm48k);
            if (_noiseMuted)
                return;
        }
       
        if (_filter)
            _filter->process(pcm48k, BLOCK_SIZE_48K);

        // Transcode to SLIN_48K
        uint8_t slin48k[BLOCK_SIZE_48K * 2];
        _transcoder1.encode(pcm48k, BLOCK_SIZE_48K, slin48k, BLOCK_SIZE_48K * 2);
        
        MessageWrapper outFrame(Message::Type::AUDIO, CODECType::IAX2_CODEC_SLIN_48K,
            BLOCK_SIZE_48K * 2, slin48k, frame.getOrigMs(), frame.getRxMs());
        outFrame.setSource(frame.getSourceBusId(), frame.getSourceCallId());
        outFrame.setDest(frame.getDestBusId(), frame.getDestCallId());

        _dtmfPass(outFrame);
    }
    else {
        assert(false);
    }
}

}

}
