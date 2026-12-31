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
#include <cstring>
#include <algorithm>
#include <iostream>
#include <sstream>
#include <cmath>
#include <cassert>

#include <kc1fsz-tools/Log.h>

#include "IAX2Util.h"
#include "Message.h"
#include "Transcoder_SLIN_48K.h"
#include "LineRadio.h"

using namespace std;

namespace kc1fsz {

/**
 * Floating-point complex number
 */
struct cf32 {

    float r = 0;
    float i = 0;

    cf32() : r(0), i(0) {}
    cf32(float ar, float ai) : r(ar), i(ai) {}
    cf32(const cf32& other) : r(other.r), i(other.i) { }

    float mag() const {
        return std::sqrt(magSquared());
    }
    float magSquared() const {
        return r * r + i * i;
    }
    /**
     * @returns Phase angle in radians.
     */
    float phase() const {
        return std::atan2(i, r);
    }
    /**
     * @returns this number plus b.
     */
    cf32 add(cf32 b) const {
        return cf32(r + b.r, i + b.i);
    }
    /**
     * @returns this number times b.
     */
    cf32 mult(cf32 b) const {
        return cf32(r * b.r - i * b.i, r * b.i + i * b.r);
    }
};

/**
 * This is an out-of-the-book implementation to use for sanity checking.
*/
static void simpleDFT(cf32* in, cf32* out, uint16_t n) {
    for (uint16_t k = 0; k < n; k++) { 
        float sumreal = 0;
        float sumimag = 0;
        for (uint16_t t = 0; t < n; t++) {  // For each input element
            float angle = 2.0 * PI * (float)t * (float)k / (float)n;
            sumreal +=  in[t].r * std::cos(angle) + in[t].i * std::sin(angle);
            sumimag += -in[t].r * std::sin(angle) + in[t].i * std::cos(angle);
        }
        out[k].r = sumreal / (float)n;
        out[k].i = sumimag / (float)n;
    }
}

// A very nice tool for testing/building:
// https://naturalstatenetwork.com/atb.html

vector<LineRadio::ToneStep> LineRadio::parseToneSeq(const char* toneSeq) {

    vector<ToneStep> result;
    const string seq(toneSeq);
    size_t start = 0;

    while ((start = seq.find('(', start)) != string::npos) {
        const size_t end = seq.find(')', start);
        if (end == string::npos)
            break;
        vector<unsigned> v;
        stringstream values(seq.substr(start + 1, end - start - 1));
        string value;
        while (getline(values, value, ','))
            v.push_back(std::max(0, atoi(value.c_str())));
        start = end + 1;
        // The last two are the duration and the level
        if (v.size() < 3 || v.size() > MAX_TONES + 2)
            continue;
        ToneStep step;
        std::copy(v.begin(), v.end() - 2, step.freq);
        step.durMs = v[v.size() - 2];
        step.amp = std::min(v.back(), 32767u);
        result.push_back(step);
    }

    return result;
}

LineRadio::LineRadio(Log& log, Clock& clock, MessageConsumer& captureConsumer, 
    unsigned busId, unsigned callId,
    unsigned destBusId, unsigned destCallId, 
    unsigned signalDestLineId, unsigned networkDestLineId) 
:   _log(log),
    _clock(clock),
    _captureConsumer(captureConsumer),
    _busId(busId),
    _callId(callId),
    _destBusId(destBusId), 
    _destCallId(destCallId),
    _signalDestLineId(signalDestLineId),
    _networkDestLineId(networkDestLineId),
    _startTimeMs(_clock.time()),
    _injectTonePhi(0),
    _playState(&_clock, PlayState::STATE_IDLE) {

    _resampler.setRates(48000, 8000);

    _injectToneOmega = 2.0f * 3.1415926f * 400.0f / 48000.0f;

    _plToneOmega = 2.0f * 3.1415926f * 88.5f / 48000.0f;
    _plTonePhi = 0;
    _plTonePhiAdjust = 0;
    _plToneAmp = 0;
    _plToneEnabled = false;
    _chickenDelayMs = 0;
}

void LineRadio::resetStatistics() {
    _captureClipCount = 0;
    _capturePcmValueMax = 0;
    _capturePcmValueSum = 0;
    _capturePcmValueCount = 0;
    _playClipCount = 0;
    _playPcmValueMax = 0;
    _playPcmValueSum = 0;
    _playPcmValueCount = 0;
    _fftMaxMag = 0;
    _fftMaxFreq = 0;
    // Prepare for another capture
    _fftTrigger = true;
}

void LineRadio::setCaptureDelay(unsigned ms) { 
    _captureDelayLineThreshold = ms / BLOCK_PERIOD_MS; 
    // Here we clear existing content in case the new delay is shorter
    _captureDelayLine = queue<PCM16Frame>();
}

/**
 * This is where played audio comes in from the outside.
 */
void LineRadio::consume(const Message& msg) {

    // This is a hardware signal coming in from the outside
    if (msg.isSignal(Message::SignalType::COS_ON)) {
        _setCosStatus(true);
    } 
    // This is a hardware signal coming in from the outside
    else if (msg.isSignal(Message::SignalType::COS_OFF)) {
        _setCosStatus(false);
    }    
    // NOTE: Tone generation will override. 
    else if (msg.getType() == Message::Type::AUDIO) {

        // If a tone was requested we ignore inbound audio
        if (_playState == PlayState::STATE_TONE_PLAYING)
            return;

        _playEndedNoVoice = false;

        // Detect transitions from silence to playing
        if (_playState == PlayState::STATE_IDLE)
            _playSpurtStart();

        // Once some audio comes along then we switch into play state regardless of
        // what the state machine might have been doing before.
        _playState.setState(PlayState::STATE_PLAYING);

        assert(msg.size() == BLOCK_SIZE_48K * 2);

        int16_t pcm48k_2[BLOCK_SIZE_48K];

        // #### TODO: LOOKING INTO REMOVING THIS CASE
        if (msg.getFormat() == CODECType::IAX2_CODEC_SLIN_48K) {
            // Convert the SLIN_48K LE into 16-bit PCM audio
            Transcoder_SLIN_48K transcoder;
            transcoder.decode(msg.body(), msg.size(), pcm48k_2, BLOCK_SIZE_48K);
        }
        else if (msg.getFormat() == CODECType::IAX2_CODEC_PCM_48K) {
            // In this case no conversion is needed
            memcpy(pcm48k_2, msg.body(), BLOCK_SIZE_48K * 2);
        }
        else assert(false);

        _playedSinceTick = true;
        if (_ownToneSounds())
            _addOwnTone(pcm48k_2, BLOCK_SIZE_48K);

        // Here is where statistical analysis and/or local recording can take 
        // place for diagnostic purposes.
        _analyzePlayedAudio(pcm48k_2, BLOCK_SIZE_48K);

        // Augment the audio with the PL tone
        //_addPlTone(pcm48k_2, BLOCK_SIZE_48K);

        // Call down to do the actual play on the hardware
        PlayStatus ps = _play(pcm48k_2);
        if (ps == PlayStatus::STATUS_ERROR)
            _log.error("USB audio interface error");
        else if (ps == PlayStatus::STATUS_FULL)
            _log.error("Play buffer overflow");

        _lastPlayedFrameMs = _clock.time();
    }
    // What was being played has ended. Without this, it is taken to be a station that 
    // stopped with no unkey.
    else if (msg.isSignal(Message::SignalType::PLAY_END)) {
        PayloadPlayEnd payload;
        assert(msg.size() == sizeof(payload));
        memcpy(&payload, msg.body(), sizeof(payload));
        if (!payload.voice)
            _playEndedNoVoice = true;
        else if (payload.unkeyed) {
            if (_playState == PlayState::STATE_PLAYING) {
                if (!_heldByCos())
                    _courtesyAfterPlay(true);
            }
            // (the unkey came after the end of the audio)
            else if (_playState == PlayState::STATE_COURTESY_WAIT && _courtesyTone == COURTESY_REMOTE)
                _courtesyNow();
        }
    }
    else if (msg.isSignal(Message::SignalType::TONE)) {

        PayloadTone payload;
        assert(msg.size() == sizeof(payload));
        memcpy(&payload, msg.body(), msg.size());

        // Enable some tone generation
        setToneFreq(payload.freq);

        // This takes priority over whatever the state machine was doing
        _ownTone = false;
        if (_playState == PlayState::STATE_IDLE)
            _playSpurtStart();

        _playState.setState(PlayState::STATE_TONE_PLAYING, payload.durationMs, 
            PlayState::STATE_HANG_START);
    }    
    else if (msg.isSignal(Message::SignalType::DTMF_GEN)) {
        
        char symbol = 0;

        // Extract the symbol that was requested
        {
            PayloadDtmfGen payload;
            assert(msg.size() == sizeof(payload));
            memcpy(&payload, msg.body(), sizeof(payload));
            symbol = payload.symbol;
        }

        // Build a request message and send to the bridge
        {
            PayloadDtmfPress payload = { .symbol = symbol };
            MessageWrapper msg(Message::Type::SIGNAL, Message::SignalType::DTMF_PRESS, 
                sizeof(payload), (const uint8_t*)&payload, 0, _clock.time());
            msg.setSource(_busId, _callId);
            msg.setDest(_destBusId, _destCallId);
            _captureConsumer.consume(msg);
        }
    }
}

/**
 * This is parallel to consume() above. This is used to generate a frame 
 * of audio when tone is enabled.
 */
void LineRadio::_generateToneFrame() {

    int16_t pcm48k_2[BLOCK_SIZE_48K];

    // Each tone is at the level asked for, unless all of them together would clip
    unsigned count = 0;
    for (unsigned t = 0; t < MAX_TONES; t++)
        if (_toneOmega[t] != 0)
            count++;
    const float amp = count ? std::min(_toneAmpTarget, 1.0f / (float)count) : 0;

    for (unsigned i = 0; i < BLOCK_SIZE_48K; i++) {
        float sum = 0;
        for (unsigned t = 0; t < MAX_TONES; t++) {
            if (_toneOmega[t] == 0)
                continue;
            sum += std::cos(_tonePhi[t]);
            // IMPORTANT: Phase continuity at all times
            _tonePhi[t] += _toneOmega[t];
        }
        pcm48k_2[i] = std::clamp(32767.0f * amp * sum, -32767.0f, 32767.0f);
    }

    // Avoids strange artifacts when phi becomes very large and precision problems
    // creep in.
    for (unsigned t = 0; t < MAX_TONES; t++)
        _tonePhi[t] = std::fmod(_tonePhi[t], 2.0f * 3.1415926f);

    _playGenerated(pcm48k_2);
}

void LineRadio::_playGenerated(int16_t* pcm48k_2) {

    // Here is where statistical analysis and/or local recording can take 
    // place for diagnostic purposes.
    _analyzePlayedAudio(pcm48k_2, BLOCK_SIZE_48K);

    // Augment the audio with the PL tone
    _addPlTone(pcm48k_2, BLOCK_SIZE_48K);

    // Call down to do the actual play on the hardware
    if (_play(pcm48k_2) != PlayStatus::STATUS_OK)
        _log.error("Tone play error");

    _lastPlayedFrameMs = _clock.time();
}

LineRadio::PlayStatus LineRadio::_play(int16_t* pcm48k) {
    // Pre-emphasis is for all that the radio sends, with speech and tones
    if (_audio)
        _audio->outProcess(pcm48k, BLOCK_SIZE_48K);
    return _playPCM48k(pcm48k, BLOCK_SIZE_48K);
}

void LineRadio::oneSecTick() {

    int radioRxDb = dbVfs(_capturePcmValueMax);
    int radioTxDb = -99;
    
    if (_capturePcmValueCount) {
        uint32_t avg = _capturePcmValueSum / _capturePcmValueCount;
        //float magDb = 20.0 * std::log10(2.0f * _fftMaxMag / 32767.0f);
        //_log.info("RXLEVEL %6u %5.1f %5.1f %6.0f at %4.0f Hz", 
        //    _captureClipCount, dbVfs(_capturePcmValueMax), dbVfs(avg),
        //    magDb, _fftMaxFreq);
        _log.info("RXLEVEL %6u %5.1f %5.1f", 
            _captureClipCount, dbVfs(_capturePcmValueMax), dbVfs(avg));
    }

    //if (_playPcmValueCount) {
    //    uint32_t avg = _playPcmValueSum / _playPcmValueCount;
    //    _log.info("TXLEVEL %6u %5.1f %5.1f", _playClipCount, dbVfs(_playPcmValueMax), dbVfs(avg));
    //    radioTxDb = dbVfs(_playPcmValueMax);
    //}

    PayloadCallLevels payload;
    payload.rx0Db = radioRxDb;
    payload.rx1Db = -99;
    payload.tx0Db = radioTxDb;
    payload.tx1Db = -99;

    _sendSignal(Message::SignalType::CALL_LEVELS, &payload, sizeof(payload));

    resetStatistics();

    // Send the talker ID if we are actively capturing audio
    if (_clock.isInWindow(_lastCaptureMs, 2000))
        _sendTalkerId();
}

void LineRadio::_sendSignal(Message::SignalType type, void* body, unsigned len) {
    _sendSignal(type, body, len, _destBusId, _destCallId);
}

void LineRadio::_sendSignal(Message::SignalType type, void* body, unsigned len,
    unsigned destLineId, unsigned destCallId) {
    MessageWrapper msg(Message::Type::SIGNAL, type, len, (const uint8_t*)body, 
        0, _clock.time());
    msg.setSource(_busId, _callId);
    msg.setDest(destLineId, destCallId);
    _captureConsumer.consume(msg);
}

void LineRadio::audioRateTick(uint32_t tickMs) {

    _checkTimeouts();
    _runPlayStateMachine();

    // If necessary, push tone into the audio system
    if (_playState == PlayState::STATE_TONE_PLAYING || 
        _playState == PlayState::STATE_COURTESY_PLAYING)
        _generateToneFrame();
    else if (_playState == PlayState::STATE_OWN_TONE && _ownToneSounds()) {
        int16_t pcm48k[BLOCK_SIZE_48K] = { 0 };
        _addOwnTone(pcm48k, BLOCK_SIZE_48K);
        _playGenerated(pcm48k);
    }
    _playedSinceTick = false;
}

void LineRadio::_checkTimeouts() {

    if (_capturing &&
        _clock.isPast(_lastCapturedFrameMs + _captureSilenceIntervalMs)) {
        _capturing = false;
        _captureEnd();
    }
}

void LineRadio::_sendTalkerId() {
    char talkerId[32];
    strcpyLimited(talkerId, _callsign.c_str(), 32);
    _sendSignal(Message::SignalType::CALL_TALKERID, talkerId, strlen(talkerId) + 1);
}

void LineRadio::_signalOpen(bool echo, float echoGainDb) {    

    // Generate the same kind of call start message that would
    // come from the IAX2Line after a new connection.
    PayloadCallStart payload;
    payload.codec = CODECType::IAX2_CODEC_SLIN_48K;
    payload.bypassJitterBuffer = true;
    payload.echo = echo;
    payload.echoGainDb = echoGainDb;
    payload.startMs = _clock.time();
    payload.localNumber[0] = 0;
    snprintf(payload.remoteNumber, sizeof(payload.remoteNumber), "radio");
    payload.originated = true;
    payload.permanent = true;
    _sendSignal(Message::SignalType::CALL_START, &payload, sizeof(payload));

    // Get back to the idle state
    if (_playState == PlayState::STATE_IDLE) {
    }
    else {
        _playSpurtEnd();
        _playState.setState(PlayState::STATE_IDLE);
    }

    // Kick into the playing mode so that there is some audio 
    // indication that the interface is opened.  
    _playState.setState(PlayState::STATE_PLAYING);
    _playSpurtStart();
}

void LineRadio::_signalClose() {
    PayloadCallEnd payload;
    payload.localNumber[0] = 0;
    snprintf(payload.remoteNumber, sizeof(payload.remoteNumber), "radio");
    _sendSignal(Message::SignalType::CALL_END, &payload, sizeof(payload));
}

// This method is called by the hardware interface when a complete frame of PCM
// audio has been captured.

void LineRadio::_processCapturedAudio(const int16_t* pcm48k_1, unsigned frameLen) {

    const bool audioCaptureEnabled = (_cosActive && _ctcssActive);

    // DTMF always runs on non-delayed data in case we need to mute
    if (audioCaptureEnabled) {
        int16_t flat[BLOCK_SIZE_48K];
        if (_audio && _audio->isRxOn()) {
            memcpy(flat, pcm48k_1, sizeof(flat));
            _detectDTMF(_audio->rxForDtmf(flat, BLOCK_SIZE_48K) ? flat : pcm48k_1, BLOCK_SIZE_48K);
        } 
        else
            _detectDTMF(pcm48k_1, BLOCK_SIZE_48K);
    }
       
    // Let the delay build up 
    while (_captureDelayLine.size() < _captureDelayLineThreshold) 
        _captureDelayLine.push(PCM16Frame::makeSilence(BLOCK_SIZE_48K));

    // Put the new frame onto the delay line
    if (_startTrimPending || _startTrimActive) {
        int16_t trimmed[BLOCK_SIZE_48K];
        assert(frameLen == BLOCK_SIZE_48K);
        memcpy(trimmed, pcm48k_1, sizeof(trimmed));
        _trimStart(trimmed, frameLen);
        _captureDelayLine.push(PCM16Frame(trimmed, frameLen));
    }
    else
        _captureDelayLine.push(PCM16Frame(pcm48k_1, frameLen));

    // Pull off the delayed frame for processing
    const PCM16Frame activeFrame = _captureDelayLine.front();
    _captureDelayLine.pop();

    uint32_t nowMs = _clock.time();
    uint32_t idealNowMs = _captureStartMs + (_captureCount * BLOCK_PERIOD_MS);
    _captureCount++;

    // The processing steps are only done if capture is enabled, otherwise
    // the new audio data is just dropped.
    if (audioCaptureEnabled) {

        // Transition detect, the beginning of a capture "run"
        if (!_capturing) {
            _capturing = true;
            // Force a synchronization of the actual system clock and 
            // the timestamps that will be put on the generated frames.
            _captureStartMs = nowMs;
            // (this one is the first: the next is 20 ms after it)
            _captureCount = 1;
            idealNowMs = nowMs;
            _captureStart();
            if (_captureFilter)
                _captureFilter->reset();
            if (_captureLimiter)
                _captureLimiter->reset();
            if (_audio)
                _audio->rxStart(_lastCapturedFrameMs ? nowMs - _lastCapturedFrameMs : 60000);
        }
        _lastCapturedFrameMs = _clock.time();

        // Here is where statistics and possibly recording happens
        _analyzeCapturedAudio(activeFrame.data(), BLOCK_SIZE_48K);

        // Here is where distribution of the new block through the rest of the system happens
        // (the levels above, and DTMF, are of the audio as it was received)
        if (_dtmfMuted) {
        }
        else if (_audio && _audio->isRxOn()) {
            int16_t processed[BLOCK_SIZE_48K];
            _processReceived(activeFrame.data(), processed);
            _distributeCapturedAudio(processed, BLOCK_SIZE_48K, nowMs, idealNowMs, true);
        }
        else if (_captureFilter) {
            int16_t filtered[BLOCK_SIZE_48K];
            memcpy(filtered, activeFrame.data(), sizeof(filtered));
            _captureFilter->process(filtered, BLOCK_SIZE_48K);
            _distributeCapturedAudio(filtered, BLOCK_SIZE_48K, nowMs, idealNowMs);
        } 
        else 
            _distributeCapturedAudio(activeFrame.data(), BLOCK_SIZE_48K, nowMs, idealNowMs);
    }
}

void LineRadio::_processReceived(const int16_t* frame, int16_t* out) {
    // (float all the way to the limiter: a gain on the way may go over full scale)
    float x[BLOCK_SIZE_48K];
    std::copy(frame, frame + BLOCK_SIZE_48K, x);
    _audio->rxBefore(x, BLOCK_SIZE_48K);
    if (_captureFilter)
        _captureFilter->process(x, BLOCK_SIZE_48K);
    _audio->rxAfter(x, BLOCK_SIZE_48K);
    if (_captureLimiter) {
        float* ch[1] = { x };
        _captureLimiter->process(ch, BLOCK_SIZE_48K);
    }
    for (unsigned i = 0; i < BLOCK_SIZE_48K; i++)
        out[i] = (int16_t)std::lround(std::clamp(x[i], -32767.0f, 32767.0f));
}

/**
 * Silences the start of a transmission, and fades in after it so that this doesn't make
 * a click of its own.
 */
void LineRadio::_trimStart(int16_t* pcm48k, unsigned frameLen) {

    const int FADE = AUDIO_RATE / 500;

    if (_startTrimPending) {
        _startTrimPending = false;
        _startTrimActive = true;
        // This block was captured in the 20 ms until now, some of it before COS started
        const int32_t sinceCosMs = (int32_t)(_clock.time() - _cosStartMs);
        _startTrimSamples = ((int)_startTrimMs - sinceCosMs + (int)BLOCK_PERIOD_MS) * (int)(AUDIO_RATE / 1000);
    }

    for (unsigned i = 0; i < frameLen; i++, _startTrimSamples--) {
        if (_startTrimSamples > 0)
            pcm48k[i] = 0;
        else if (_startTrimSamples > -FADE)
            pcm48k[i] = (int16_t)((int)pcm48k[i] * -_startTrimSamples / FADE);
        else {
            _startTrimActive = false;
            break;
        }
    }
}

void LineRadio::_analyzeCapturedAudio(const int16_t* frame, unsigned frameLen) {

    _lastFullCaptureMs = _clock.time();
    _lastCaptureMs = _clock.timeUs() / 1000;

    // Power
    for (unsigned i = 0; i < frameLen; i++) {
        int16_t sample = abs(frame[i]);
        if (sample > _clipThreshold) {
            _captureClipCount++;
            _captureClips++;
        }
        if (sample > _capturePcmValueMax)
            _capturePcmValueMax = sample;
        _capturePcmValueSum += sample;
        _capturePcmValueCount++;
    }

    // Perform rolling FFT
    if (_fftEnabled && _fftTrigger) {

        // Slide everything to the left to make room for a new block
        //memmove(_fftBlock, _fftBlock + BLOCK_SIZE_48K, sizeof(int16_t) * (FFT_SIZE - BLOCK_SIZE_48K));
        //memcpy(_fftBlock + FFT_SIZE - BLOCK_SIZE_48K, frame, BLOCK_SIZE_48K);

        // NOTE: FFT SIZE IS SMALLER THAN FRAME SIZE!
        cf32 inBlock[FFT_SIZE];
        for (unsigned i = 0; i < FFT_SIZE; i++) {
            inBlock[i].r = frame[i];
            inBlock[i].i = 0;
        }
        cf32 outBlock[FFT_SIZE];
        simpleDFT(inBlock, outBlock, FFT_SIZE);

        // Find largest power
        for (unsigned i = 1; i < FFT_SIZE / 2; i++) {
            if (outBlock[i].mag() > _fftMaxMag) {
                _fftMaxMag = outBlock[i].mag();
                _fftMaxFreq = (48000.0f / (float)FFT_SIZE) * (float)i;
            }
        }

        _fftTrigger = false;
    }
}

void LineRadio::_detectDTMF(const int16_t* block, unsigned blockLen) {

    // Decimate from 48k to 8k
    int16_t pcm8k[BLOCK_SIZE_8K];
    assert(_resampler.getInBlockSize() == BLOCK_SIZE_48K);
    assert(_resampler.getOutBlockSize() == BLOCK_SIZE_8K);
    _resampler.resample(block, blockLen, pcm8k, BLOCK_SIZE_8K);

    // #### TODO: COME UP WITH A WAY TO SILENCE THE DTMF

    for (unsigned i = 0; i < BLOCK_SIZE_8K; i += amp::DtmfDecoder::BLOCK) {

        const char symbol = _dtmfDecoder.process(pcm8k + i);
        if (!symbol)
            continue;
        _log.info("DTMF %c (low tone %.0f dB, high tone %.0f dB)", symbol, 
            _dtmfDecoder.getLowDb(), _dtmfDecoder.getHighDb());

        PayloadDtmfPress payload;
        payload.symbol = symbol;
        MessageWrapper msg(Message::Type::SIGNAL, Message::SignalType::DTMF_PRESS, 
            sizeof(payload), (const uint8_t*)&payload, 0, _clock.time());
        msg.setSource(_busId, _callId);
        msg.setDest(_destBusId, _destCallId);
        _captureConsumer.consume(msg);

        if (_dtmfMute && !_dtmfMuted) {
            _log.info("DTMF: nothing more of this transmission is sent");
            _dtmfMuted = true;
            // To the others it ends here
            _sendSignal(Message::SignalType::RADIO_UNKEY, 0, 0);
        }
    }
}

void LineRadio::_distributeCapturedAudio(const int16_t* block, unsigned blockLen,
    uint32_t actualCaptureMs, uint32_t idealCaptureMs, bool isLimited) {

    assert(blockLen == BLOCK_SIZE_48K);

    // Make an SLIN_48K buffer in CODEC format.
    uint8_t outBuffer[BLOCK_SIZE_48K * 2];
    Transcoder_SLIN_48K transcoder;

    int16_t limited[BLOCK_SIZE_48K];

    if (_injectToneActive) {
        int16_t toneBlock[BLOCK_SIZE_48K];
        for (unsigned i = 0; i < BLOCK_SIZE_48K; i++) {
            toneBlock[i] = _injectToneAmp * std::cos(_injectTonePhi) * 32767.0f;
            _injectTonePhi += _injectToneOmega;
        }
        _injectTonePhi = std::fmod(_injectTonePhi, 2.0f * 3.1415926f);
        transcoder.encode(toneBlock, blockLen, outBuffer, BLOCK_SIZE_48K * 2);
    } else {
        if (_captureLimiter && !isLimited) {
            memcpy(limited, block, sizeof(limited));
            _captureLimiter->process(limited, BLOCK_SIZE_48K);
            block = limited;
        }
        transcoder.encode(block, blockLen, outBuffer, BLOCK_SIZE_48K * 2);
    }

    // Make an audio message and send it to the listeners for processing
    MessageWrapper msg(Message::Type::AUDIO, CODECType::IAX2_CODEC_SLIN_48K,
        BLOCK_SIZE_48K * 2, outBuffer, 0, idealCaptureMs);
    msg.setSource(_busId, _callId);
    msg.setDest(_destBusId, _destCallId);

    _captureConsumer.consume(msg);
}

void LineRadio::_analyzePlayedAudio(const int16_t* frame, unsigned frameLen) {   
    for (unsigned i = 0; i < frameLen; i++) {
        int16_t sample = abs(frame[i]);
        if (sample > _clipThreshold) {
            _playClipCount++;
            _playClips++;
        }
        if (sample > _playPcmValueMax)
            _playPcmValueMax = sample;
        _playPcmValueSum += sample;
        _playPcmValueCount++;
    }
    _tsFrameCount++;
}

void LineRadio::_captureStart() {
    if (_record) {
        _captureRecordCounter++;
        _log.info("Started audio capturing %u-%u", _startTimeMs, _captureRecordCounter);
    }
}

void LineRadio::_captureEnd() {
    // Send the unkey message 
    _sendSignal(Message::SignalType::RADIO_UNKEY, 0, 0);
}

void LineRadio::_playSpurtStart() {

    _plToneOn();
    if (_audio)
        _audio->outStart();

    // Generate a PTT ON signal
    _sendSignal(Message::SignalType::PTT_ON, 0, 0, _signalDestLineId, 
        Message::UNKNOWN_CALL_ID);

    if (_record) {
        _playRecordCounter++;
        _log.info("Started audio playing %u-%u", _startTimeMs, _playRecordCounter);
    }
    _tsFrameCount = 0;
}

void LineRadio::_playSpurtEnd() {
    // Generate a PTT OFF signal
    _sendSignal(Message::SignalType::PTT_OFF, 0, 0, _signalDestLineId, 
        Message::UNKNOWN_CALL_ID);
    _plToneOff();
}

void LineRadio::_setCosStatus(bool cosActive) {   
    // Look for transitions
    if (cosActive && !_cosActive) {

        _receiveSwitch(true);
        _log.info("COS active");
        _cosActive = true;    
        _dtmfMuted = false;

        _startTrimActive = false;
        _startTrimPending = _startTrimMs > 0;
        if (_startTrimPending) {
            _cosStartMs = _clock.time();
            // (with a squelch tail trim there is audio from before COS too)
            _silenceDelayLine();
        }
        
        if (_triggerTone) {
            _injectToneActive = true;
        }

        // Keyed again before our own courtesy tone finished: leave it out
        _ownTone = false;
        if (_playState == PlayState::STATE_OWN_TONE)
            _playState.setState(PlayState::STATE_HANG_END);

        if (_hwSidetone && _playState != PlayState::STATE_TONE_PLAYING) {
            if (_playState == PlayState::STATE_IDLE)
                _playSpurtStart();
            _playState.setState(PlayState::STATE_PLAYING);
            _lastPlayedFrameMs = _clock.time();
        }

    } else if (!cosActive && _cosActive) {

        _receiveSwitch(false);
        if (_heldByCos() && _playState == PlayState::STATE_PLAYING)
            _lastPlayedFrameMs = _clock.time();
        _log.info("COS inactive");
        _cosActive = false;
        
        _injectToneActive = false;

        // What the delay still holds is the squelch tail. It must not be heard at the 
        // start of the next transmission if that comes soon.
        _silenceDelayLine();

        // Generate an UNKEY signal on the negative transition
        _sendSignal(Message::SignalType::RADIO_UNKEY, 0, 0);

        _cosEnded = true;
        _cosEndMs = _clock.time();
        _courtesyAfterCos();
    }
}

void LineRadio::_silenceDelayLine() {
    for (size_t n = _captureDelayLine.size(); n > 0; n--) {
        _captureDelayLine.pop();
        _captureDelayLine.push(PCM16Frame::makeSilence(BLOCK_SIZE_48K));
    }
}

void LineRadio::_courtesyStart(CourtesyTone which) {
    _courtesyTone = which;
    _playState.setState(PlayState::STATE_COURTESY_WAIT, _courtesyDelayMs, 
        PlayState::STATE_COURTESY_START);
}

/** The tone starts with the next block. */
void LineRadio::_courtesyNow() {
    _playState.setState(PlayState::STATE_COURTESY_START);
    // (to the first step, and that to its tone)
    _runPlayStateMachine();
    _runPlayStateMachine();
}

/**
 * Something that was played has ended.
 * @param unkeyed It was a station that says that it unkeyed: its tone doesn't wait
 */
void LineRadio::_courtesyAfterPlay(bool unkeyed) {
    const CourtesyTone which = COURTESY_REMOTE;
    // The tone for our own transmission is still to come, or isn't finished: one is enough
    if (_ownTone) {
        _cosEnded = false;
        _playState.setState(PlayState::STATE_OWN_TONE);
        return;
    }
    // Did it end with our own transmission? Then it was that transmission (duplex: the
    // audio that is received is played too), or something that went on under it, and the 
    // tone for that was there.
    const uint32_t tailMs = 300;
    const bool own = _cosEnded && !_cosActive && (int32_t)(_lastPlayedFrameMs - _cosEndMs) <= (int32_t)tailMs;
    _cosEnded = false;
    // (With nothing linked it wasn't a station: an announcement, for example)
    if (own || !_courtesyEnabled || _courtesyTones[which].empty() || !_isLinked() || _playEndedNoVoice)
        _playState.setState(PlayState::STATE_HANG_START);
    else {
        _courtesyStart(which);
        if (unkeyed)
            _courtesyNow();
    }
}

/**
 * Our own transmission has ended. Its tone always comes: if a linked station (or speech) is 
 * being heard, over that.
 */
void LineRadio::_courtesyAfterCos() {
    if (_playState == PlayState::STATE_TONE_PLAYING)
        return;
    const bool playing = _playState == PlayState::STATE_PLAYING;
    if (!playing)
        _cosEnded = false;
    const CourtesyTone which = _ownCourtesyTone();
    if (!_courtesyEnabled || _courtesyTones[which].empty())
        return;
    if (_playState == PlayState::STATE_IDLE)
        _playSpurtStart();
    _ownTone = true;
    _ownToneWhich = which;
    _ownToneDueMs = _clock.time() + _courtesyDelayMs;
    _ownToneStepPtr = 0;
    _ownToneSamples = 0;
    _setToneFreqs(0, 0);
    if (!playing)
        _playState.setState(PlayState::STATE_OWN_TONE);
}

void LineRadio::_addOwnTone(int16_t* pcm48k, unsigned frameLen) {
    const vector<ToneStep>& steps = _courtesyTones[_ownToneWhich];
    for (unsigned i = 0; i < frameLen; i++) {
        while (_ownToneSamples == 0) {
            if (_ownToneStepPtr >= steps.size()) {
                _ownTone = false;
                _setToneFreqs(0, 0);
                return;
            }
            const ToneStep& step = steps[_ownToneStepPtr++];
            _setToneFreqs(step.freq, MAX_TONES);
            _toneAmpTarget = (float)step.amp / 32767.0f;
            _ownToneSamples = step.durMs * (AUDIO_RATE / 1000);
        }
        _ownToneSamples--;
        pcm48k[i] = std::clamp((float)pcm48k[i] + _toneSample(), -32767.0f, 32767.0f);
    }
    // (it ended with this block)
    if (_ownToneSamples == 0 && _ownToneStepPtr >= steps.size()) {
        _ownTone = false;
        _setToneFreqs(0, 0);
    }
}

/** The next sample of the tones that are set */
float LineRadio::_toneSample() {
    unsigned count = 0;
    float sum = 0;
    for (unsigned t = 0; t < MAX_TONES; t++) {
        if (_toneOmega[t] == 0)
            continue;
        count++;
        sum += std::cos(_tonePhi[t]);
        // IMPORTANT: Phase continuity at all times. (Kept small, for its precision.)
        _tonePhi[t] += _toneOmega[t];
        if (_tonePhi[t] > 2.0f * 3.1415926f)
            _tonePhi[t] -= 2.0f * 3.1415926f;
    }
    // Each tone is at the level asked for, unless all of them together would clip
    return count ? 32767.0f * std::min(_toneAmpTarget, 1.0f / (float)count) * sum : 0;
}

void LineRadio::setToneEnabled(bool b) {
    _ownTone = false;
    if (b) {
        if (_playState == PlayState::STATE_IDLE)
            _playSpurtStart();
        _playState.setState(PlayState::STATE_TONE_PLAYING);
    }
    else 
        _playState.setState(PlayState::STATE_HANG_START);
}

void LineRadio::setToneFreq(float hz) {
    const unsigned f = std::max(0.0f, std::round(hz));
    _setToneFreqs(&f, 1);
}

void LineRadio::_setToneFreqs(const unsigned* hz, unsigned count) {
    for (unsigned t = 0; t < MAX_TONES; t++) {
        const float omega = t < count ? 2.0f * 3.1415926f * (float)hz[t] / (float)AUDIO_RATE : 0;
        // A tone that starts does so from zero, to avoid a click
        if (_toneOmega[t] == 0)
            _tonePhi[t] = -3.1415926f / 2.0f;
        _toneOmega[t] = omega;
    }
}

/**
 * Sets the target tone amplitude. Target is achieved using a ramp to avoid
 * harsh transitions (i.e. "clicks").
 */
void LineRadio::setToneLevel(float dbv) {
    _toneAmpTarget = dbvToPeak(dbv);
}

void LineRadio::_plToneOn() {
    _plToneEnabled = true;
    _plTonePhiAdjust = 0;
}

void LineRadio::_plToneOff() {
    _plToneEnabled = false;
}

void LineRadio::_plToneChicken() {
    _plToneEnabled = false;
}

void LineRadio::_addPlTone(int16_t* pcm48k, unsigned blockSize) {    
    if (_plToneEnabled) 
        for (unsigned i = 0; i < blockSize; i++) {
            float a = (float)_plToneAmp * std::cos(_plTonePhi + _plTonePhiAdjust);
            pcm48k[i] += (int16_t)a;
            _plTonePhi += _plToneOmega;
        }
}

void LineRadio::_runPlayStateMachine() {

    if (_playState == PlayState::STATE_PLAYING && _ownToneSounds() && !_playedSinceTick)
        // What it was played over has stopped: the rest of it by itself, without a gap
        _playState.setState(PlayState::STATE_OWN_TONE);
    else if (_playState == PlayState::STATE_OWN_TONE) {
        if (!_ownTone)
            _playState.setState(PlayState::STATE_HANG_START);
    }
    else if (_playState == PlayState::STATE_PLAYING) {
        // Detect transitions from audio to silence
        if (!_heldByCos() && _clock.isPast(_lastPlayedFrameMs + _playSilenceIntervalMs))
            _courtesyAfterPlay();
    }
    else if (_playState == PlayState::STATE_COURTESY_START) {
        _courtesyToneStepPtr = 0;
        _setToneFreqs(0, 0);
        _playState.setState(PlayState::STATE_COURTESY_SEQ);
    }
    else if (_playState == PlayState::STATE_COURTESY_SEQ) {
        // Finished with the tone sequence?
        const vector<ToneStep>& steps = _courtesyTones[_courtesyTone];
        if (_courtesyToneStepPtr >= steps.size())
            _playState.setState(PlayState::STATE_HANG_START);
        else {
            // Move to the next step in the sequence
            _setToneFreqs(steps[_courtesyToneStepPtr].freq, MAX_TONES);
            _toneAmpTarget = (float)steps[_courtesyToneStepPtr].amp / 32767.0f;
            _playState.setState(PlayState::STATE_COURTESY_PLAYING, 
                steps[_courtesyToneStepPtr].durMs, 
                PlayState::STATE_COURTESY_SEQ);
            _courtesyToneStepPtr++;
        }
    }
    else if (_playState == PlayState::STATE_HANG_START) {
        _playState.setState(PlayState::STATE_HANG_WAIT, _hangDelayMs, 
            PlayState::STATE_HANG_END);
    }
    else if (_playState == PlayState::STATE_HANG_END) {
        if (_chickenDelayMs) {
            _plToneChicken();
            _playState.setState(PlayState::STATE_CHICKEN_WAIT, _chickenDelayMs, 
                PlayState::STATE_CHICKEN_END);
        } 
        else {
            _playState.setState(PlayState::STATE_CHICKEN_END);
        }
    }
    else if (_playState == PlayState::STATE_CHICKEN_END) {
        _playSpurtEnd();
        _playState.setState(PlayState::STATE_IDLE);
    }
}

}
