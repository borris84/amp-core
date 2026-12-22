/**
 * Copyright (C) 2026, Bruce MacKinnon KC1FSZ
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
#include <queue>
#include <vector>

#include "PCM16Frame.h"
#include "SubAudibleDetector.h"
#include "ParrotSummary.h"
#include "Line.h"
#include "IAX2Util.h"
#include "Message.h"
#include "MessageConsumer.h"

namespace kc1fsz {

class Log;
class Clock;

    namespace amp {

/**
 * This is a special line that calls into the bridge and then makes recordings/paybacks
 * of audio activity.
 */
class LineParrot : public Line {
public:

     /**
     * @param consumer This is the sink interface that received messages
     * will be sent to. 
     */
    LineParrot(Log& log, Clock& clock, unsigned lineId, MessageConsumer& consumer, 
        unsigned audioDestLineId, unsigned ttsLineId);

    int open();
    void close();
    void setParrotLevelThresholds(std::vector<int>& thresholds) { _levelThresholds = thresholds; }
    /** True: the level ("good", "high"...) is from the average, not the peak */
    void setParrotLevelFromAverage(bool a) { _levelFromAverage = a; }
    void setTrace(bool a) { _trace = a; }

    struct AudioStats {
        bool good = false;
        float peakPower = 0;
        float avgPower = 0;
        // A PL tone (CTCSS) or DCS code under the audio, if there is one. These
        // add to the peak and average above.
        SubAudibleDetector::CtcssResult ctcss;
        SubAudibleDetector::DcsResult dcs;
    };

    /**
     * Performs analysis of an audio recording
     * @param detectSubAudible Look for a PL tone or DCS code too.
     */
    static AudioStats analyzeRecording(const std::vector<PCM16Frame>& audio48k, 
        bool detectSubAudible = true);

    /**
     * @param node The caller's node number, if known (for {node} in a summary).
     * @returns What there is to say about an analysis, for ParrotSummary.
     */
    static ParrotSummary::Values summaryValues(const AudioStats& stats, 
        const std::vector<int>& levelThresholds, const std::string& node = "",
        bool levelFromAverage = false);

    /**
     * @returns A statement of the audio analysis, suitable for TTS, in the 
     * built-in wording (BridgeCall uses a ParrotSummary that can be customized).
     */
    static std::string summarizeAnalysis(const AudioStats& stats, 
        std::vector<int>& levelThresholds);

    // ----- Line/MessageConsumer-----------------------------------------------------

    virtual void consume(const Message& m);

    // ----- Runnable -------------------------------------------------------

    virtual void audioRateTick(uint32_t tickTimeMs);

private:

    enum State {
        STATE_LISTENING,
        STATE_RECORDING,
        STATE_POST_RECORDING_TTS,
        STATE_PAUSE_AFTER_RECORDING,
        STATE_PLAYING
    };

    void _setState(State state);
    void _endRecording();
    void _endAnalysisTTS();

    // #### TODO: CONSIDER MOVING SOME OF THIS STUFF TO Line
    void _requestTTS(const char* prompt);
    void _sendSignal(Message::SignalType type, void* body, unsigned len);
    void _sendSignal(Message::SignalType type, void* body, unsigned len,
        unsigned destLineId, unsigned destCallId);

    Log& _log;
    Clock& _clock;
    const unsigned _lineId;
    const unsigned _callId = 1;
    MessageConsumer& _bus;
    // Where the inbound audio gets sent
    const unsigned _audioDestLineId;
    // Where the text-to-speech requests get sent
    const unsigned _ttsLineId;
    bool _enabled = false;
    // Enables detailed network tracing
    bool _trace = false;

    State _state = State::STATE_LISTENING;
    uint64_t _stateStartMs = 0;
    uint64_t _lastAudioRxMs = 0;

    // The audio captured from the caller
    std::queue<PCM16Frame> _captureQueue;
    unsigned _captureQueueDepth = 0;

    std::queue<PCM16Frame> _playQueue;
    std::vector<int> _levelThresholds;
    bool _levelFromAverage = false;
};
    }
}
