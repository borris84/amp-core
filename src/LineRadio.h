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
#include <memory>
#include <fstream>
#include <string>
#include <vector>
#include <queue>

#include "DtmfDecoder.h"
#include "kc1fsz-tools/StateMachine.h"

#include "AudioFilter.h"
#include "BrickWallLimiter.h"
#include "PCM16Frame.h"
#include "amp/Ampersand.h"
#include "amp/Resampler.h"

// #### TODO: MOVE INCLUDE FILES FOR THIS PROJECT
#include "AudioCoreOutputPort.h"
#include "IDToneGenerator.h"
#include "Tx.h"
#include "TxControl.h"

#include "Line.h"

#define FFT_SIZE (512)

namespace kc1fsz {

class Log;
class MessageConsumer;
class Clock;

class LineRadio : public Line, public AudioCoreOutputPort, public Tx {
public:

    /**
     * Example for sanity: 0dBv is 0.5 Vp.
     */
    static float dbvToPeak(float dbv) {
        return pow(10, (dbv / 20)) * 0.5;
    }

    static float dbVfs(int16_t v) {
        float fv = (float)v / 32767.0;
        if (fv == 0)
            return -96;
        return 20.0 * log10(fv);
    }

    /**
     * Represents one step in a tone sequence.
     */
    static const unsigned MAX_TONES = 4;

    struct ToneStep {
        // Played together. The ones that are 0 aren't used; all 0 is a pause.
        unsigned freq[MAX_TONES] = { 0 };
        unsigned durMs = 0;
        // Of each frequency (32767 is full scale)
        unsigned amp = 0;
    };

    /**
     * A utility function that takes a sequence of tone steps and returns a vector of 
     * them. A step is one to four frequencies, the duration and the level, ex: 
     * (440,100,2048) or (350,440,100,2048). Anything else is left out.
     */
    static std::vector<ToneStep> parseToneSeq(const char* toneSeq);

    LineRadio(Log&, Clock&, MessageConsumer& consumer, unsigned busId, unsigned callId,
        unsigned audioDestLineId, unsigned audioDestCallId, 
        unsigned signalDestLineId, unsigned networkDestLineId);

    void resetStatistics();

    // ------ Configuration ---------------------------------------------------

    /**
     * @brief Sets the callsign that is transmitted as the talker ID for this
     * radio.
     */
    void setCallsign(const char* c) { _callsign = c; }

    void setHangDelay(unsigned ms) { _hangDelayMs = ms; }
    /** 
     * The wait before a courtesy tone. There is none after a linked station that says that it 
     * unkeyed (PLAY_END).
     */
    void setCourtesyDelay(unsigned ms) { _courtesyDelayMs = ms; }

    /**
     * The courtesy tones, each for the end of a different transmission:
     */
    enum CourtesyTone {
        // This station keyed (COS), and there are stations linked to hear it
        COURTESY_LOCAL,
        // A linked station keyed
        COURTESY_REMOTE,
        // This station keyed (COS), and nothing is linked
        COURTESY_UNLINKED,
        // This station keyed (COS), and all that is linked is monitored: nobody hears it
        COURTESY_MONITOR,
        COURTESY_COUNT
    };

    void setCourtesyEnabled(bool b) { _courtesyEnabled = b; }
    void setCourtesyTone(CourtesyTone which, const char* ct) { _courtesyTones[which] = parseToneSeq(ct); }
    /** Only the tone after played audio (the one tone that there was before). */
    void setCourtesyTone(const char* ct) { setCourtesyTone(COURTESY_REMOTE, ct); }

    /**
     * Tells how many stations are linked, which decides between the courtesy tones.
     * Without it there is always taken to be one.
     */
    void setLinkCounter(std::function<unsigned()> f) { _linkCounter = f; }

    /**
     * Tells how many of the linked stations hear this one (not those that are only 
     * monitored). Without it they all do.
     */
    void setListenerCounter(std::function<unsigned()> f) { _listenerCounter = f; }

    /**
     * The squelch tail trim: captured audio is delayed by this much (in steps of 20 ms), 
     * and what is still held when COS ends is never sent. 
     */
    void setCaptureDelay(unsigned ms);

    /**
     * The start trim: what is captured in the first ms after COS starts (and before it) 
     * is silenced, ex: for the click of a push-to-talk switch. Nothing is delayed.
     */
    void setCaptureStartTrim(unsigned ms) { _startTrimMs = ms; }

    /**
     * When a DTMF digit is heard, nothing more of that transmission goes out (the
     * digits after it are still recognized).
     */
    void setDtmfMute(bool on) { _dtmfMute = on; }

    /**
     * The sound card itself plays what it receives while COS is active (see _receiveSwitch()).
     * None of that comes through here, so COS is what keeps the transmitter keyed. The hang 
     * time and the courtesy tones are as with the sidetone that is mixed by the program.
     */
    void setHardwareSidetone(bool on) { _hwSidetone = on; }

    /** Something that all of the captured audio goes through (ex: noise reduction), or null. */
    void setCaptureFilter(std::unique_ptr<amp::AudioFilter> f) { _captureFilter = std::move(f); }

    /** 
     * The audio processing (see AudioProcessing), or null. The level meters get the received
     * audio from before it.
     */
    void setAudio(amp::RadioAudio* a) { _audio = a; }

    /**
     * No sample of the received audio that is sent on is over this (dBFS). It is the last 
     * thing that is done to the audio, with a look-ahead (and so a delay) of 1 ms. The level 
     * meters and DTMF detection get the audio from before it.
     */
    void setCaptureLimiter(float ceilingDb) { 
        _captureLimiter = std::make_unique<amp::BrickWallLimiter>(1, ceilingDb, 100.0f, 
            AUDIO_RATE, AUDIO_RATE / 1000); }

    // ----- MessageConsumer -------------------------------------------------
    
    void consume(const Message& frame);

    // ----- Runnable2 ---------------------------------------------------------
    
    virtual void oneSecTick();
    virtual void audioRateTick(uint32_t tickMs);

    // ----- AudioCoreOutputPort ------------------------------------------------

    virtual bool isAudioActive() const { return _isPlaying(); }
    virtual void setToneEnabled(bool b);
    virtual void setToneFreq(float hz);
    virtual void setToneLevel(float dbv);
    virtual void resetDelay() { }

    // ----- Tx ------------------------------------------------------------------

    // #### TODO: CONSOLIDATE RUNNABLE STUFF
    virtual void run() { }
    virtual int getId() const { return 0; }
    virtual void setEnabled(bool en) { }
    virtual bool getEnabled() const { return true; }
    virtual void setPtt(bool ptt) { }
    virtual bool getPtt() const { return false; } 
    // Tx Configuration 
    virtual void setPLToneMode(PLToneMode mode) { }
    virtual void setPLToneFreq(float hz) { }
    virtual void setPLToneLevel(float db) { }
    virtual void setCtMode(CourtesyToneGenerator::Type ctType) { }
    // ### TODO: IS THIS NEEDED ANYMORE?
    virtual CourtesyToneGenerator::Type getCourtesyType() const { 
        return CourtesyToneGenerator::Type::FAST_UPCHIRP; 
    }

protected:

    void _sendSignal(Message::SignalType type, void* body, unsigned len);
    void _sendSignal(Message::SignalType type, void* body, unsigned len,
        unsigned destLineId, unsigned destCallId);

    enum PlayStatus {
        STATUS_OK,
        STATUS_FULL,
        STATUS_ERROR
    };

    /**
     * This function is called to do the actual playing of the 48K PCM.
     * Since it possible that the underlying hardware may have a finite
     * buffer, it's possible that this will report a busy status and
     * require the block to be re-attempted later.
     *
     * This must be all or nothing!
     */
    virtual PlayStatus _playPCM48k(int16_t* pcm48k_2, unsigned blockSize) = 0;

    virtual void _playSpurtStart();
    virtual void _playSpurtEnd();

    void _checkTimeouts();

    void _generateToneFrame();
    void _analyzePlayedAudio(const int16_t* frame, unsigned frameLen);

    /**
     * This should be called whenever the hardware as captured a complete 
     * frame, regardless of signals or anything else. This is where the 
     * decision is made to proceed with distribution.
     */
    void _processCapturedAudio(const int16_t* frame, unsigned frameLen);

    /**
     * Performs any requested statistical analysis.
     */
    void _analyzeCapturedAudio(const int16_t* frame, unsigned frameLen);

    /**
     * Performs DTMF detection
     */
    void _detectDTMF(const int16_t* block, unsigned blockLen);

    /**
     * This method takes a block of audio and passes it out for distribution
     * on the bus.
     */
    void _distributeCapturedAudio(const int16_t* frame, unsigned frameLen,
        uint32_t actualCaptureMs, uint32_t idealCaptureMs, bool limited = false);

    /** The audio processing, the capture filter and the limiter. @param out Gets the result */
    void _processReceived(const int16_t* frame, int16_t* out);

    /** Everything that is played goes through here */
    PlayStatus _play(int16_t* pcm48k);

    void _sendTalkerId();

    void _captureStart();
    void _captureEnd();

    void _setCosStatus(bool cos);

    /** COS has changed. Called first, before anything else is done about it. */
    virtual void _receiveSwitch(bool on) { }

    void _signalOpen(bool echo, float echoGainDb);
    void _signalClose();

    bool _isPlaying() const { return _playState == PlayState::STATE_COURTESY_PLAYING || 
        (_playState == PlayState::STATE_OWN_TONE && _ownToneSounds()) ||
        _playState == PlayState::STATE_TONE_PLAYING ||
        _playState == PlayState::STATE_PLAYING; }

    Log& _log;
    Clock& _clock;
    MessageConsumer& _captureConsumer;
    const unsigned _busId, _callId;
    const unsigned _destBusId, _destCallId;
    const unsigned _signalDestLineId;
    const unsigned _networkDestLineId;
    const uint32_t _startTimeMs;

    uint32_t _captureStartMs = 0;
    uint32_t _captureCount = 0;

    // Primarily used for setting the talker ID
    std::string _callsign;

    // This resampler is configured to go from 48K->8K ahead of the DTMF detection
    amp::Resampler _resampler;
    amp::DtmfDecoder _dtmfDecoder;

    bool _cosActive = false;
    bool _hwSidetone = false;
    bool _ctcssActive = true;

    unsigned _tsFrameCount = 0;

    bool _capturing = false;
    uint32_t _lastPlayedFrameMs = 0;
    uint32_t _lastCapturedFrameMs = 0;
    uint64_t _lastCaptureMs = 0;
    // If we go silent for this amount of time the playback is assumed
    // to have ended. 
    uint32_t _playSilenceIntervalMs = 20 * 4;
    // If we go silent for this amount of time the capture is assumed to have ended. 
    uint32_t _captureSilenceIntervalMs = 20 * 4;

    bool _record = false;
    unsigned _playRecordCounter = 0;
    unsigned _captureRecordCounter = 0;

    float _toneAmpTarget = dbvToPeak(-10);
    // The tones that are playing together (0: not used)
    float _toneOmega[MAX_TONES] = { 0 };
    float _tonePhi[MAX_TONES] = { 0 };

    void _setToneFreqs(const unsigned* hz, unsigned count);

    // Statistical analysis
    uint32_t _captureClipCount = 0;
    int16_t _capturePcmValueMax = 0;
    uint32_t _capturePcmValueSum = 0;
    uint32_t _capturePcmValueCount = 0;
    uint32_t _playClipCount = 0;
    int16_t _playPcmValueMax = 0;
    uint32_t _playPcmValueSum = 0;
    uint32_t _playPcmValueCount = 0;
    uint32_t _lastFullCaptureMs = 0;
    // Following David NR9V's standard
    int16_t _clipThreshold = 32432;
    unsigned _captureClips = 0;
    unsigned _playClips = 0;

    bool _injectToneActive = false;
    // -10dBFS
    float _injectToneAmp = 0.31;
    float _injectToneOmega = 2.0f * 3.1415926f * 440.0f / 48000.0f;
    float _injectTonePhi = 0;

    bool _fftEnabled = false;
    int16_t _fftWindow[FFT_SIZE] = {};
    int16_t _fftBlock[FFT_SIZE] = {};
    float _fftMaxMag = 0;
    float _fftMaxFreq = 0;
    bool _fftTrigger = false;

    bool _triggerTone = false;

private:

    void _plToneOn();
    void _plToneOff();
    void _plToneChicken();

    /**
     * This takes the existing audio and adds the PL tone
     */
    void _addPlTone(int16_t* pcm48k, unsigned blockSize);

    void _runPlayStateMachine();

    /** Keyed by our own transmission, which the sound card plays */
    bool _heldByCos() const { return _hwSidetone && _cosActive; }

    bool _isLinked() const { return !_linkCounter || _linkCounter() > 0; }
    /** The tone for the end of this station's own transmission. */
    CourtesyTone _ownCourtesyTone() const {
        return !_isLinked() ? COURTESY_UNLINKED : 
            _listenerCounter && _listenerCounter() == 0 ? COURTESY_MONITOR : COURTESY_LOCAL;
    }
    void _courtesyAfterPlay(bool unkeyed = false);
    void _courtesyAfterCos();
    /** The own tone is due (or was started and isn't finished) */
    bool _ownToneSounds() const { return _ownTone && (int32_t)(_clock.time() - _ownToneDueMs) >= 0; }
    /** Adds the next part of the own tone to a block. */
    void _addOwnTone(int16_t* pcm48k, unsigned frameLen);
    float _toneSample();
    /** Plays a block of tone that was made here. */
    void _playGenerated(int16_t* pcm48k);
    void _courtesyStart(CourtesyTone which);
    void _courtesyNow();

    enum PlayState {
        STATE_IDLE,
        // In this state audio is actually being played
        STATE_PLAYING,
        STATE_TONE_PLAYING,
        STATE_COURTESY_WAIT,
        STATE_COURTESY_START,
        STATE_COURTESY_SEQ,
        STATE_COURTESY_PLAYING,
        // Nothing is being played but our own tone, or the wait for it
        STATE_OWN_TONE,
        STATE_HANG_START,
        STATE_HANG_WAIT,
        STATE_HANG_END,
        STATE_CHICKEN_WAIT,
        STATE_CHICKEN_END
    };

    StateMachine _playState;

    unsigned _hangDelayMs = 0;
    unsigned _courtesyDelayMs = 0;
    bool _courtesyEnabled = true;
    std::vector<ToneStep> _courtesyTones[COURTESY_COUNT];
    // The one that is waiting or playing
    CourtesyTone _courtesyTone = COURTESY_REMOTE;
    std::function<unsigned()> _linkCounter;
    std::function<unsigned()> _listenerCounter;
    bool _cosEnded = false;
    // What was played didn't end with a station (speech, a recording): no tone after it
    bool _playEndedNoVoice = false;
    uint32_t _cosEndMs = 0;
    unsigned _courtesyToneStepPtr = 0;
    // The tone for the end of our own transmission always comes, over whatever is being 
    // played then. (Only while the state is STATE_PLAYING or STATE_OWN_TONE.)
    bool _ownTone = false;
    CourtesyTone _ownToneWhich = COURTESY_LOCAL;
    uint32_t _ownToneDueMs = 0;
    unsigned _ownToneStepPtr = 0;
    // What is left of its step
    unsigned _ownToneSamples = 0;
    // Whether there was audio to play since the last tick
    bool _playedSinceTick = false;

    // All captured audio packets get passed through this delay. This enables features
    // like DTMF mute and squelch tail elimination.
    std::queue<PCM16Frame> _captureDelayLine;
    std::unique_ptr<amp::AudioFilter> _captureFilter;
    std::unique_ptr<amp::BrickWallLimiter> _captureLimiter;
    amp::RadioAudio* _audio = nullptr;
    // This controls the minimum size of the capture delay line
    unsigned _captureDelayLineThreshold = 0;

    void _trimStart(int16_t* pcm48k, unsigned frameLen);
    void _silenceDelayLine();

    bool _dtmfMute = false;
    // Until COS ends
    bool _dtmfMuted = false;

    unsigned _startTrimMs = 0;
    uint32_t _cosStartMs = 0;
    // COS has just started: how much there is to silence isn't known until the next block
    bool _startTrimPending = false;
    bool _startTrimActive = false;
    // The samples until the end of the trim (less than 0: in the fade after it)
    int _startTrimSamples = 0;

    unsigned _chickenDelayMs = 0;
    float _plToneOmega = 0;
    float _plTonePhi = 0;
    float _plTonePhiAdjust = 0;
    unsigned _plToneAmp = 0;
    bool _plToneEnabled = false;
};

}
