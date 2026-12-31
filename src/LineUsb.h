/**
 * Copyright (C) 2025, Bruce MacKinnon KC1FSZ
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

#include <fstream>
#include <cmath>
#include <functional>

// NOTE: This may be the real ALSA library or a mock, depending on the
// platfom that we are builing for.
#include <alsa/asoundlib.h>

#include "kc1fsz-tools/fixedqueue.h"

#include "Message.h"
#include "LineRadio.h"

// The maximum number of pollfds that are supported.
#define MAX_POLL_FDS (4)

namespace kc1fsz {

class Log;
class MessageConsumer;
class Clock;

/**
 * The switch of a sound card that puts its microphone input straight on its output ("Mic 
 * Playback"). It is kept open, so that using it is quick.
 */
class MicPlayback {
public:
    ~MicPlayback() { close(); }
    /** 
     * Sets the level, and mutes it.
     * @returns 0, -1: the sound card has no such switch, -2: it has no such level.
     */
    int open(const char* deviceName, int levelDb);
    /** Mutes it */
    void close();
    bool isOpen() const { return _ctl != nullptr; }
    /** @returns false if the sound card didn't take it. Can be used from a signal handler. */
    bool set(bool on);
private:
    struct _snd_ctl* _ctl = nullptr;
};

class LineUsb : public LineRadio {
public:

    LineUsb(Log&, Clock&, MessageConsumer& consumer, unsigned busId, unsigned callId,
        unsigned audioDestLineId, unsigned audioDestCallId, unsigned signalDestLineId,
        unsigned networkDestLineId);

    /**
     * @param cardNumber The ALSA card number. So the device name is hd:<cardNumber>.
     * @param playLevelL Used to set the "Speaker Playback Volume" control on the left.
     * in dB.
     * @param playLevelR Used to set the "Speaker Playback Volume" control on the right,
     * in dB.
     * @param captureLevel Used to set the "Mic Capture Volume" control, in dB.
     * @param echoGainDb In dB.
     * @param hwSidetone The sound card plays the microphone itself while COS is active
     * (instead of echo).
     * @param hwSidetoneDb Used to set the "Mic Playback Volume" control, in dB.
     */
    int open(int cardNumber, int playLevelL, int playLevelR, int captureLevel, 
        bool echo = false, float echoGainDb = 0.0, bool hwSidetone = false, int hwSidetoneDb = 0);

    void close();

    /** For when the program is stopped: nothing else would mute it. */
    void muteSidetone() { if (_micPlayback.isOpen()) _micPlayback.set(false); }
        
    unsigned getUnderrunCount() const { return _underrunCount; }

    /**
     * The sound card is kept playing, silence when there is nothing else, and new audio goes 
     * this far behind what it is playing (ms). Less is a shorter delay, but it runs out sooner 
     * when the program is late. 0: it is started for each transmission, which takes it about
     * 30 ms that then stay for all of it. Before open().
     */
    void setPlayDelayMs(unsigned ms) { _playDelayMs = ms; }

    /** @param on Line up the audio tick with the capture (see Runnable2) */
    void setTickAlign(bool on) { _tickAlign = on; }

    // ----- Runnable ---------------------------------------------------------

    virtual int getPolls(pollfd* fds, unsigned fdsCapacity);
    virtual bool run2();
    virtual void oneSecTick();
    virtual void audioRateTick(uint32_t tickMs);
    uint64_t getCaptureTimeUs() const override { return _tickAlign ? _captureDoneUs : 0; }
    bool isAudioIdle() const override { 
        return !_clock.isInWindow(_lastSoundMs, 500) && !_cosActive; }

protected:

    /**
     * Called when the base class determines that a talkspurt is finished.
     */
    virtual void _playSpurtEnd();

    void _receiveSwitch(bool on) override;

    /**
     * This function is called to do the actual playing of the 48K PCM.
     */
    virtual PlayStatus _playPCM48k(int16_t* pcm48k_2, unsigned blockSize);

private:

    int _open();
    void _close();
    void _captureIfPossible();
    void _playIfPossible();

    static void _sndCloser(snd_pcm_t* h) { snd_pcm_close(h); }

    // All of the parameters sent to the original open call, saved for re-open.
    int _openCardNumber = 0;
    int _openPlayLevelL = 0;
    int _openPlayLevelR = 0;
    int _openCaptureLevel = 0;
    bool _openEcho = false;
    float _openEchoGainDb = 0;
    bool _openHwSidetone = false;
    int _openHwSidetoneDb = 0;

    MicPlayback _micPlayback;

    bool _openRequested = false;
    bool _isOpen = false;
    snd_pcm_t* _playH = 0;
    snd_pcm_t* _captureH = 0;

    // The poll FDs will be extracted when the sound system is opened
    pollfd _playFds[MAX_POLL_FDS];
    unsigned _playFdCount = 0;
    pollfd _captureFds[MAX_POLL_FDS];
    unsigned _captureFdCount = 0;

    // Buffer used to capture a full audio block. This is 
    // a mono 48k PCM buffer.
    int16_t _captureAccumulator[BLOCK_SIZE_48K] = {};
    unsigned _captureAccumulatorSize = 0;

    // Buffer used to play a full audio block. We leave a bit of extra
    // space in case of slight timing differences between the SequencingBuffer
    // playout clock and the USB clock.
    static const unsigned PLAY_ACCUMULATOR_CAPACITY = BLOCK_SIZE_48K * 3; 
    int16_t _playAccumulator[PLAY_ACCUMULATOR_CAPACITY]= {};
    unsigned _playAccumulatorSize = 0;

    // Indicates that a talkspurt is active
    bool _tsRunning = false;
    // See setPlayDelayMs()
    unsigned _playDelayMs = 0;
    PlayStatus _playSteady(const int16_t* pcm48k, unsigned frames);
    void _steadyTick();
    bool _playedThisTick = false;
    uint64_t _steadyStartMs = 0;
    unsigned _ranOutCount = 0;
    // When something other than silence was last played
    uint64_t _lastSoundMs = 0;
    bool _tickAlign = false;
    // When the last block was captured
    uint64_t _captureDoneUs = 0;
    // This flag is set when something unrecoverable happens. It will cause the 
    // sound system to re-initialize.
    bool _fatalError = false;
    bool _fastRecoveryAttempted = false;
    // The last time a hardware write was called.
    uint64_t _lastWriteMs = 0;
    // The last time a hardware write resulted in an overrun (-EAGAIN)
    uint64_t _lastWriteOverrunMs = 0;

    // ----- Diagnostic/Statistical Data ----------------------------------------

    unsigned _underrunCount = 0;
    unsigned _captureErrorCount = 0;
    unsigned _playErrorCount = 0;
    unsigned _lastDelayFrames = 0;
};

// ====== Utility Functions ======================================================

/**
 * Sets the value on a mixer element
 */
int setMixer(const char* deviceName, const char *paramName, unsigned count, int v1, int v2);
int setMixer1(const char* deviceName, const char *paramName, int v);
int setMixer2(const char* deviceName, const char *paramName, int v1, int v2);

int convertMixerValueToDb(const char* deviceName, const char* paramName, int value, int* db);
int convertMixerDbToValue(const char* deviceName, const char* paramName, int dB, int* value);

/**
 * Visits each legal mixer value in dB.

 * @returns 0 if the range was obtained. -1 means that the device name was invalid. -2 means 
 * that the parameter is not found.
 */
int visitMixerRangeDb(const char* deviceName, const char* paramName, std::function<void(int)> cb);

}
