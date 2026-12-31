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

#include <deque>
#include <functional>
#include <queue>

#include "itu-g711-plc/Plc.h"

#include "amp/Ampersand.h"
#include "amp/Resampler.h"
#include "AudioFilter.h"
#include "EmphasisFilter.h"
#include "amp/SequencingBufferStd.h"

#include "IAX2Util.h"
#include "MessageConsumer.h"
#include "Transcoder_G711_ULAW.h"
#include "Transcoder_SLIN_8K.h"
#include "Transcoder_SLIN_16K.h"
#include "Transcoder_SLIN_48K.h"
#include "Transcoder_G726.h"
#include "Transcoder_GSM.h"
#include "Transcoder_G722.h"
#include "Transcoder_Opus.h"
#include "KerchunkFilter.h"
#include "BrickWallLimiter.h"
#include "DtmfMuteDetector.h"
#include "NoiseDetector.h"
#include <memory>

namespace kc1fsz {

class Log;
class Clock;

    namespace amp {

/**
 * A chain of functionality that needs to be handled on an input to a conference:
 * 
 * 1. De-jitter, identification of interpolation needs.
 * 2. PLC (if possible)
 * 3. Transcodes/resamples to SLIN_48K for internal processing.
 * 4. Kerchunk filtering
 */
class BridgeIn : public MessageConsumer {
public:

    BridgeIn();

    void init(Log* log, Log* traceLog, Clock* clock) { 
        _log = log; 
        _traceLog = traceLog;
        _clock = clock; 
        _jitBuf.setTraceLog(traceLog);
        _kerchunkFilter.init(log, clock);
    }

    void setSink(std::function<void(const Message& msg)> sink) { _sink = sink; }

    /**
     * The squelch trim of this caller: the audio is delayed by this much (rounded to
     * 20 ms), and when the far end stops sending the audio that is still being held is 
     * thrown away. So the audio starts this much later and ends when it was going to,
     * minus its last trimMs: for a squelch tail that can't be shortened at the source.
     * Takes effect at the start of the next transmission. 0 is no trim.
     */
    void setTrimMs(unsigned ms) { _trimFramesWanted = (ms + BLOCK_PERIOD_MS / 2) / BLOCK_PERIOD_MS; }
    unsigned getTrimMs() const { return _trimFramesWanted * BLOCK_PERIOD_MS; }

    using FilterFactory = std::function<std::unique_ptr<amp::AudioFilter>()>;

    /**
     * Something that the audio of this caller goes through (ex: noise reduction), from 
     * the start of the next transmission. The archive has the audio without it.
     * @param make Makes one, or null for none. 
     */
    void setFilter(const FilterFactory* make) { _filterWanted = make; }

    /**
     * Corrects the emphasis of this caller, from the start of the next transmission. It comes 
     * before the DTMF and noise checks and the filter above: they get what everybody hears. 
     * (The archive and setPlainTap() have the audio without it.)
     */
    void setEmphasis(EmphasisKind kind) { _emphasisWanted = kind; }

    /**
     * Mutes a caller that sends DTMF, from the first digit to the end of its transmission
     * (an unkey, or half a second with no audio). Nobody hears the start of the digit: the
     * audio is held for DTMF_HOLD_FRAMES, which is longer than it takes to be sure of it,
     * and what is held is thrown away. Off by default (and then nothing is held).
     */
    void setDtmfMute(bool on);
    static constexpr unsigned DTMF_HOLD_FRAMES = 3;
    /** Called with the digit when a caller is muted */
    void setDtmfMutedTap(std::function<void(char)> tap) { _dtmfMutedTap = tap; }
    /** 
     * The far end says (not in the audio) that a digit was pressed: the same, if it is 
     * transmitting.
     */
    void dtmfPressed(char digit);
    /**
     * Mutes a caller that sends nothing but noise (see NoiseDetector) for periodMs, until the
     * end of its transmission, as for DTMF. What came before that has been heard: nothing is 
     * held.
     * @param periodMs 0 turns it off
     * @param clipMs How much of the noise is kept, in memory (see noiseClip())
     */
    void setNoiseMute(unsigned periodMs, float minDb, unsigned clipMs);
    void setNoiseMutedTap(std::function<void(NoiseDetector::Kind)> tap) { _noiseMutedTap = tap; }
    bool isNoiseMuted() const { return _noiseMuted; }
    /** The noise of the last transmission that was muted for it (48K) */
    const std::vector<int16_t>& noiseClip() const { return _noiseClip; }

    /** The transmission that is going on (or the last one) was muted for DTMF */
    bool isDtmfMuted() const { return _dtmfMuted; }

    /**
     * Called with every block of audio that this call sends us, as the CODEC delivers it: 
     * at the CODEC's own sampling rate (8000, 16000 or 48000), after the 
     * decoding and the loss concealment and before it is resampled to the 48K
     * that is used inside. Used to archive what callers send.
     * @param silent True if every sample in the block is zero.
     */
    using NativeTap = std::function<void(const int16_t* pcm, unsigned samples, 
        unsigned sampleRate, bool silent)>;
    void setNativeTap(NativeTap tap) { _nativeTap = tap; }

    /**
     * Called with what the caller sends (BLOCK_SIZE_48K samples at 48K), before the mutes and 
     * the noise reduction. Not for silence that isn't part of a transmission.
     */
    void setPlainTap(std::function<void(const int16_t* pcm48k)> tap) { _plainTap = tap; }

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

    /**
     * Frames with nothing but zeros in them are dropped when they aren't part of a
     * transmission that has had sound in it (some stations send them all the time).
     * After sound they are kept, so that a pause (ex: a noise gate) doesn't unkey
     * everybody who is listening: until the far end unkeys or stops sending, or
     * for 5 s if it has never unkeyed. False keeps all of them (the parrot: a 
     * transmission with no sound in it is still a transmission).
     */
    void setDropSilentFrames(bool d) { _dropSilent = d; }

    /** A fixed delay for the jitter buffer (0: none) */
    void setJitterBufferInitialMargin(unsigned ms);

    /** The jitter buffer's delay follows the network, between these two. */
    void setJitterBufferAdaptive(unsigned minMs, unsigned maxMs) { 
        _jitBuf.setAdaptiveMargin(minMs, maxMs); }

    void setCodec(CODECType codecType);

    CODECType getCodec() const { return _codecType; }

    void setStartTime(uint32_t ms) { 
        _jitBuf.setStartMs(ms);
    }

    // (the clock is in ms since 1970: it doesn't fit in 32 bits)
    uint64_t getLastUnkeyMs() const { return _lastUnkeyMs; }
    /** The far end has said that it unkeyed, and there is nothing left to play from before that. */
    bool isUnkeyed() const { return _unkeyPending && _jitBuf.empty() && _dtmfQueue.empty(); }
    
    void reset() { 
        _codecType = CODECType::IAX2_CODEC_UNKNOWN;
        _jitBuf.reset();
        _lastUnkeyMs = 0;
        _lastAudioMs = 0;
        _activeStatus = false;
        _lastActiveStatusChangedMs = 0;
        _transcoder0a.reset(); 
        _transcoder0c.reset(); 
        _transcoder0d.reset(); 
        _transcoder0e.reset(); 
        _transcoder0h.reset();
        _transcoder0f.reset(); 
        _transcoder0g.reset(); 
        _transcoder1.reset(); 
        _resampler.reset(); 
        _kerchunkFilter.reset();
        _trimQueue.clear();
        _trimInTransmission = false;
        setDtmfMute(false);
        setNoiseMute(0, 0, 0);
        _noiseClip.clear();
        _lastDecodeMs = 0;
        _heardSound = false;
        _lastSoundMs = 0;
        _lastGoodFrameMs = 0;
        _lastInOrigMs = 0;
        _unkeyPending = false;
        _unkeyOrigMs = 0;
        _settleUntilMs = 0;
    }

    // Statistics

    unsigned getClipCount() const;

    /**
     * @returns Peak power reading seen across trailing second in dBFS
     */
    //float getPeakPower() const;

    /**
     * @returns Average power across trailing second in dBFS
     */
    //float getAvgPower() const;

    /**
     * @returns The last time any audio was processed
     */
    uint64_t getLastAudioMs() const { return _lastAudioMs; }

    /** 
     * Audio that has come in and hasn't been played out yet (in the jitter 
     * buffer): the end of a transmission is still to come out after its unkey.
     */
    bool isPlayoutPending() const { return !_jitBuf.empty(); }

    /**
     * @returns True if audio is actively being received.
     */
    bool isActive() const { return _activeStatus; }

    /**
     * @returns True if audio has been received within the last few
     * seconds.
     */
    bool isActiveRecently() const;

    /** 
     * @returns The last time the active status transitioned (in either
     * direction).
     */
    uint64_t getActiveStatusChangedMs() const { return _lastActiveStatusChangedMs; }

    void setKerchunkFilterEnabled(bool b) {
        _kerchunkFilter.setEnabled(b);
    }

    void setKerchunkFilterEvaluationIntervalMs(unsigned ms) { 
        _kerchunkFilter.setEvaluationIntervalMs(ms); 
    }

    // ----- Runnable2 --------------------------------------------------------

    void audioRateTick(uint32_t tickMs);

    // ----- MessageConsumer ---------------------------------------------------

    /**
     * This is used when a message comes into the call, most likely
     * from one of the lines.
     */
    void consume(const Message& frame);

private:

    void _handleJitBufOut(const Message& msg);

    Log* _log; 
    Log* _traceLog; 
    Clock* _clock;
    std::function<void(const Message& msg)> _sink = nullptr;
    // This is the input CODEC of the user
    CODECType _codecType = CODECType::IAX2_CODEC_UNKNOWN;

    // Last time audio was processed 
    uint64_t _lastAudioMs = 0;
    NativeTap _nativeTap = nullptr;
    std::function<void(const int16_t*)> _plainTap;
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
    bool _dropSilent = true; 
    // Is a silent block (that has just come out of the jitter buffer) kept?
    bool _keepSilence(bool interpolated, uint64_t now) const;
    // The transmission that is being played out has had sound in it, and when
    // the last of it was
    bool _heardSound = false;
    uint64_t _lastSoundMs = 0;
    // When a block that wasn't a concealed one last came out of the jitter buffer
    uint64_t _lastGoodFrameMs = 0;
    // The timestamp of the last frame that arrived, and what it was at the last
    // unkey: the frames up to that one (they may still be in the jitter buffer) are
    // the transmission that ended, the ones after it aren't.
    uint32_t _lastInOrigMs = 0;
    bool _unkeyPending = false;
    uint32_t _unkeyOrigMs = 0;
    // Sound before this isn't counted (see SETTLE_MS)
    uint64_t _settleUntilMs = 0;

    // Current status, used to detect transitions  
    bool _activeStatus = false;
    // The last time the status was changed in either direction.
    uint64_t _lastActiveStatusChangedMs = 0;

    // This is the Jitter Buffer used to address timing/sequencing
    // issues on the input side of the Bridge.
    amp::SequencingBufferStd<MessageCarrier> _jitBuf;

    uint64_t _lastUnkeyMs = 0;

    Transcoder_G711_ULAW _transcoder0a;
    Transcoder_SLIN_8K _transcoder0b;
    Transcoder_SLIN_16K _transcoder0c;
    Transcoder_SLIN_48K _transcoder0d;
    Transcoder_G726 _transcoder0e;
    Transcoder_GSM _transcoder0h;
    Transcoder_G722 _transcoder0f;
    // Opus has its own concealment, so it doesn't use the PLC
    Transcoder_Opus _transcoder0g;
    // During an interpolation request: the frame that follows the gap, if 
    // it has arrived (used by Opus to recover the lost frame with FEC).
    const MessageCarrier* _fecNext = nullptr;

    // This is used to satisfy interpolation requests from
    // the Jitter Buffer.
    Plc _plc;

    // This is used to convert up to 48K
    amp::Resampler _resampler;    
    
    // This is used at the end to convert to the "bus format"
    // that is passed around internally.
    Transcoder_SLIN_48K _transcoder1;

    KerchunkFilter _kerchunkFilter;

    // The DTMF mute: a delay line, before the kerchunk filter
    void _dtmfPass(const Message& frame);
    void _dtmfTick();
    bool _dtmfHeard(const int16_t* pcm8k);
    void _dtmfStartMute(char digit);
    bool _dtmfMute = false;
    bool _dtmfMuted = false;
    std::function<void(char)> _dtmfMutedTap;
    DtmfMuteDetector _dtmfDetector;
    amp::Resampler _dtmfResampler;
    std::deque<MessageCarrier> _dtmfQueue;
    // A frame has gone in the line in this tick
    bool _dtmfPassed = false;

    // The noise mute
    void _noisePass(const int16_t* pcm8k, const int16_t* pcm48k);
    unsigned _noisePeriodMs = 0, _noiseClipMs = 0;
    float _noiseMinDb = 0;
    bool _noiseMuted = false;
    std::function<void(NoiseDetector::Kind)> _noiseMutedTap;
    NoiseDetector _noiseDetector;
    // The last of what came in, and what is kept once that was noise
    std::deque<std::vector<int16_t>> _noiseRecent;
    std::vector<int16_t> _noiseClip;

    void _pickFilter();
    const FilterFactory* _filterWanted = nullptr;
    std::unique_ptr<amp::AudioFilter> _filter;
    EmphasisKind _emphasisWanted = EmphasisKind::NONE;
    std::unique_ptr<EmphasisFilter> _emphasis;

    // The squelch trim: a delay line that is emptied (not played) when the 
    // transmission ends
    void _trimPass(const Message& frame);
    void _trimTick();
    unsigned _trimFramesWanted = 0;
    // What is used for the transmission that is going on (it doesn't change in the
    // middle of one)
    unsigned _trimFrames = 0;
    bool _trimInTransmission = false;
    // When a block last came out of the jitter buffer (audio or a concealed one).
    // Audio after a pause is a new transmission: see _newTransmission().
    uint64_t _lastDecodeMs = 0;
    void _newTransmission();
    uint64_t _trimLastFrameMs = 0;
    std::deque<MessageCarrier> _trimQueue;
};

    }
}
