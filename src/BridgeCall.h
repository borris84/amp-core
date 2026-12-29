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

#include <ctime>
#include <deque>
#include <queue>
#include <vector>
#include <string>

// 3rd party
#include <nlohmann/json.hpp>

#include "kc1fsz-tools/threadsafequeue.h"

// amp-core
#include "amp/Ampersand.h"
#include "PCM16Frame.h"
#include "Runnable2.h"
#include "MessageConsumer.h"
#include "Message.h"
#include "BridgeIn.h"
#include "BridgeOut.h"
#include "Poker.h"
#include "StatsCounters.h"
#include "ParrotSummary.h"

using json = nlohmann::json;

namespace kc1fsz {

class Log;
class Clock;

    namespace amp {

class Bridge;

/**
 * Each participant in a conference (i.e. any Line) has an instance of this class
 */
class BridgeCall : public Runnable2 {
public:

    friend class Bridge;

    static const unsigned LINE_ID = 10;
    static const unsigned CALL_ID = 1;

    /**
     * Gets the white noise buffer built, the first time (the Bridge does this when it starts)
     */
    static void initializeWhiteNoise();

    enum Mode {
        NORMAL,
        PARROT,
        TONE,
        PROGRAM,
        // The parrot listen channel: hears all parrot sessions (output and
        // live input) plus the other listeners, and talks only to the other
        // listeners. See Bridge::setParrotListen().
        LISTEN,
        // The parrot's real time echo (DTMF 6): what the caller sends comes
        // straight back. See Bridge::setParrotEcho().
        ECHO
    };

    BridgeCall();

    /**
     * One-time initialization. Connects the call to the outside world.
     * @param sink The message consumer used to request TTS and Network Tests.
     */
    void init(Bridge* bridge, Log* log, Log* traceLog, Clock* clock, 
        MessageConsumer* sink, 
        unsigned bridgeLineId, unsigned bridgeCallId, 
        unsigned ttsLineId, unsigned netTestLineId, const char* netTestBindAddr);

    /**
     * Used at the very beginning of a call.
     * @param echo Controls whether this call's transmit audio is wrapped
     * back to receive.
     * @param echoScaleQ11 A scaling factor applied to this call's transmit
     * audio when echoing it back to recieved. This number is in Q11 format
     * (i.e. 1.0 is expressed as 2048)!
     */
    void setup(unsigned lineId, unsigned callId, uint32_t startMs, CODECType codec,
        bool bypassJitterBuffer, bool echo, int16_t echoScaleQ11, 
        bool sourceAddrValidated, Mode initialMode,
        const char* remoteNodeNumber, bool permanent, bool useKerchunkFilter,
        unsigned kerchunkFilterEvaluationIntervalMs);

    void reset();

    /**
     * Called every audio tick by the Bridge. Watches for this call starting 
     * and stopping a transmission and reports it (keyups, TX time, kerchunks).
     * Each call is counted on its own, so overlapping calls add up.
     */
    void statsTick(StatsCounters& stats);
        
    bool isActive() const { return _active; }

    bool isNormal() const { return _mode == Mode::NORMAL; }
    bool isParrot() const { return _mode == Mode::PARROT; }
    bool isListen() const { return _mode == Mode::LISTEN; }
    /** In the parrot's real time echo (DTMF 6) */
    bool isEchoMode() const { return _mode == Mode::ECHO; }

    /** A brick wall limiter both ways (see BridgeIn::setLimiter) */
    void setLimiter(bool on, float ceilingDb) {
        _bridgeIn.setLimiter(on, ceilingDb);
        _bridgeOut.setLimiter(on, ceilingDb);
    }
    /** A parrot session's greeting (up to its first recording) or its goodbye */
    bool isParrotGreetingOrGoodbye() const;
    /**
     * @returns true if a listen-channel caller provided audio this tick.
     */
    bool hasListenInput() const { return isListenJoined() && _stageInSet && !_stageInSilent; }
    /** In the listen channel: its prompt is over, so it hears and is heard */
    bool isListenJoined() const { return isListen() && _listenJoined; }

    bool isPermanent() const { return _permanent; }
    bool isRadio() const { return _isRadio(); }
    bool isUnkeyed() const { return _bridgeIn.isUnkeyed(); }
    /** The stations that this radio hears in this tick */
    void setTalkers(const std::vector<const BridgeCall*>& t) {
        _talking = !t.empty();
        if (_talking)
            _talkers = t;
    }

    /**
     * @returns The channel that this call is in: 0 is the main channel, and 
     * the calls that are in the same channel are the ones that hear each other. 
     * (See Bridge::setChannels().)
     */
    unsigned getChannel() const { return _channel; }

    /**
     * @returns true if this call has had input audio in the past few
     * seconds.
     */
    bool isInputActiveRecently() const { return _bridgeIn.isActiveRecently(); }
    /** @returns True if audio is being sent to the far end. */
    bool isOutputActiveRecently() const { return _bridgeOut.isActiveRecently(); }
    /** @returns True if the far end is transmitting to us (see statsTick()). */
    bool isTransmitting() const { return _statsKeyed; }
    /** Its transmission is muted because it sent DTMF (see Bridge::setDtmfMute()) */
    bool isDtmfMuted() const { return _bridgeIn.isDtmfMuted(); }
    /** The same, because it sends noise, or it is being told so before it is dropped (see Bridge::setNoiseCheck()) */
    bool isNoiseMuted() const { return _bridgeIn.isNoiseMuted() || _noiseDropping; }

    bool equals(const BridgeCall& other) const { 
        return _active && _lineId == other._lineId && _callId == other._callId; 
    }

    // (a call muted for an RX timeout isn't heard)
    // (nor is one that isn't heard during a broadcast)
    bool hasInputAudio() const { return isNormal() && _stageInSet && !_rxMuted && !_bcMuted && !_noiseDropping; }
    /** There is input audio, but it's a pause: nothing but zeros. It keeps those who
     * are listening keyed, but it isn't a voice in the mix (the others aren't turned
     * down for it). */
    bool isInputSilent() const { return _stageInSilent; }

    // ----- RX timeout (see Bridge::setRxTimeout())
    enum class RxTimeout { NONE, MUTED, REPEATING };
    RxTimeout getRxTimeout() const { return _rxTimeout; }
    bool isRxMuted() const { return _rxMuted; }
    /** Not heard in the main channel during a broadcast. */
    bool isBroadcastMuted() const { return _bcMuted; }
    /** How long the far end has been transmitting (0 if it isn't). */
    uint64_t keyedForMs(uint64_t nowMs) const { 
        return _statsKeyed && nowMs > _statsKeyStartMs ? nowMs - _statsKeyStartMs : 0; }
    /** Something is being said or played to this call (or is on its way). */
    bool isPlayingMessage() const { return _ttsOutstanding > 0 || !_playQueue.empty(); }
    /** Plays frames to this call only, after what is already playing. */
    void playFrames(const std::vector<PCM16Frame>& frames) { 
        for (const auto& f : frames) _playQueue.push(f); }
    /** The same, but over what is being said and not instead of it (ex: a beep). */
    void playFramesOver(const std::vector<PCM16Frame>& frames) {
        if (_playQueue.empty()) _overFrames = frames.size();
        playFrames(frames); }
    /**
     * A greeting is coming, at dueMs: this call hears nothing of the conference
     * until it's over (or until it's clear that there won't be one).
     */
    void holdForGreeting(uint64_t dueMs) { _holdDueMs = std::max(_holdDueMs, dueMs); }

    std::string getInputTalkerId() const { return _talkerId; }
    
    uint64_t getInputTalkerIdChangeMs() const { return _talkerIdChangeMs; }

    void setOutputTalkerId(const char* talkerId);

    bool belongsTo(const Message& msg) const {
        return _active && 
            ((msg.getSourceBusId() == _lineId && msg.getSourceCallId() == _callId) ||
             (msg.getDestBusId() == _bridgeLineId && msg.getDestCallId() == _bridgeCallId) ||
             (msg.getDestBusId() == _bridgeLineId && msg.getDestCallId() == _sessionCallId));
    }

    bool isEcho() const { return _echo; }

    /**
     * If echo is enabled this factor is used to scale the local audio.
     * The scale is expressed in q11 format (i.e. 1.0 = 2048)
     */
    int16_t getEchoScale() const { return _echoScale; }

    std::string getRemoteNodeNumber() const { return _remoteNodeNumber; }

    /**
     * Marks the call as coming from an app (ASL App Authentication) rather 
     * than a node. In this case the "node number" is a callsign.
     */
    void setAppClient(bool a) { _appClient = a; }
    /** A call to a back door number: it gets no announcements (no telemetry). */
    void setBackdoor(bool b) { _backdoor = b; }
    bool isBackdoor() const { return _backdoor; }
    bool isAppClient() const { return _appClient; }

    /** Where the far end is, and whether we made the call. */
    void setPeer(const char* ip, unsigned port, bool originated) {
        _peerIp = ip ? ip : ""; _peerPort = port; _originated = originated;
    }
    const std::string& getPeerIp() const { return _peerIp; }
    /** It was given to the connection log (so its end is too) */
    bool isConnectLogged() const { return _connectLogged; }
    void setConnectLogged(bool l) { _connectLogged = l; }
    unsigned getPeerPort() const { return _peerPort; }
    bool isOriginated() const { return _originated; }

    /**
     * A monitor link (app_rpt ilink 2): we hear the far end, it hears 
     * nothing from us.
     */
    void setMonitor(bool m) { _monitor = m; }
    bool isMonitor() const { return _monitor; }

    /**
     * A trunk call to/from another Ampersand hub. A channel call (channel > 0)
     * carries one channel between hubs: it stays in that channel, and it
     * isn't one of the nodes (it isn't counted, listed or moved).
     */
    void setTrunk(bool trunk, unsigned channel) { _trunk = trunk; _trunkChannel = channel; }
    bool isTrunk() const { return _trunk; }
    unsigned getTrunkChannel() const { return _trunkChannel; }
    bool isTrunkChannel() const { return _trunk && _trunkChannel > 0; }

    /** When the call started, and the far end last keyed/unkeyed (0 never). */
    time_t getConnectedAt() const { return _connectedAt; }
    time_t getKeyAt() const { return _keyAt; }
    time_t getUnkeyAt() const { return _unkeyAt; }

    /**
     * @returns true if this call was recently the source of commands
     * such as DTMF, remote signaling, etc. This is often used to 
     * determine whether state change announcement should be directed
     * to the call.
     */
    bool isRecentCommander() const;

    /**
     * Requests a text-to-speech announcement to be sent to the call.
     */
    /** 
     * A text message, read when nothing else is being said (this node's own radio only).
     * No more than a few wait at a time: anyone who is connected can send them. 
     */
    void sayMessage(const std::string& text);

    /**
     * News about the nodes behind the links, for this node's own radio. It waits as text until 
     * what is before it has been said, so that what waits can still be dropped.
     */
    void sayNews(const std::string& text);
    /** Drops the news that waits (not what is being said). @returns How many */
    unsigned dropNews();

    void requestTTS(const char* prompt, unsigned preSilenceMs = 0, 
        unsigned postSilenceMs = 0);

    /**
     * Requests an audio file to be played
     */
    void requestPlayFile(const char* fullFileName, unsigned preSilenceMs = 0, 
        unsigned postSilenceMs = 0);

    /**
     * Plays pre-loaded 48K audio to this caller only, once delayMs has 
     * passed. Nothing is sent to the caller during the delay. Replaces any
     * audio that was scheduled and hasn't started yet.
     *
     * @param frames Must stay valid for the life of the call (ex: loaded 
     *   once at startup).
     */
    void scheduleAudio(const std::vector<PCM16Frame>* frames, uint32_t delayMs);

    /**
     * This extracts the call's contribution (if any) to the audio frame for the 
     * designated tick interval.
     * 
     * @param calls The total number of calls that are being combined. This
     *   is used to scale this call's contribution appropriately.
     * @param tickMs The start of the time interval for which this frame is applicable.
     * @param sacle_q11 An additional scaling factor in q11 fixed-point format. For 
     * reference, q11 is (normal / 2048.0) and a 1.0 = 2048.
     */
    void extractInputAudio(int16_t* pcmBlock, unsigned blockSize, int calls, uint32_t tickMs,
        int16_t scale_q11 = 2048);    

    /**
     * Clear the call's contribution so that we never use it again.
     */
    void clearInputAudio();

    /**
     * This provides the call with the mixed audio frame for the designated tick interval.
     * Tells the call to generate its audio output for the designated tick interval,
     * taking into account all of the various sources.
     * 
     * @param tickMs The start of the time interval for which this frame is applicable.
     * @param mixCount The number of conference talkers that are included in the pcmBlock.
     */
    void setConferenceOutput(const int16_t* pcmBlock, unsigned blockSize, uint32_t tickMs,
        unsigned mixCount);  

    /**
     * @returns Effective time of the status document for this call. Used
     * to track changes.
     */
    uint64_t getStatusDocStampMs() const;

    /**
     * @returns The latest live status document in JSON format. Generally
     * used for UI display.
     */
    json getStatusDoc() const;

    /**
     * @returns True if this call has audio levels to contribute.
     */
    bool hasAudioLevels() const;

    /**
     * @returns The latest audio levels in JSON format. Generally used for 
     * UI display.
     */
    json getLevelsDoc() const;

    /**
     * @return The latest link report for this call.
     */
    std::string getLinkReport() const { return _linkReport; }
    /** The link report without this node (which a link may say it is linked to). */
    const std::string& getLinkReportOthers() const { return _linkReportOthers; }

    unsigned getLineId() const { return _lineId; }
    unsigned getCallId() const { return _callId; }
    unsigned getBridgeLineId() const { return _bridgeLineId; }
    unsigned getBridgeCallId() const { return _bridgeCallId; }

    // ----- MessageConsumer -------------------------------------------------

    void consume(const Message& frame);

    // ----- Runnable2 --------------------------------------------------------

    void audioRateTick(uint32_t tickMs);
    void oneSecTick();

private:

    Bridge* _bridge;
    Log* _log;
    Log* _traceLog;
    Clock* _clock;
    MessageConsumer* _sink;

    bool _active = false;
    unsigned _lineId = 0;
    unsigned _callId = 0;
    std::string _remoteNodeNumber;

    // These are the IDs for the call from the perspective of the Bridge
    // and are used when communicating with things like the TTS or the
    // network tester.
    unsigned _bridgeLineId = 0;
    unsigned _bridgeCallId = 0;
    // The id that this call's requests (speech, the network test) come from:
    // new for each call, so that what is still on its way for a call that has
    // ended doesn't reach the next call in the same place
    unsigned _sessionCallId = 0;
    // When the recording started
    uint64_t _recordStartMs = 0;

    // #### TODO: MOVE TO BRIDGE
    unsigned _ttsLineId = 0;
    unsigned _netTestLineId = 0;
    std::string _netTestBindAddr;
    // #### TODO: MOVE TO BRIDGE

    bool _echo = false;
    unsigned _channel = 0;
    // Default to 1 in q11 format
    int16_t _echoScale = 2048;
    bool _sourceAddrValidated = false;
    bool _appClient = false;
    bool _backdoor = false;
    std::string _peerIp;
    unsigned _peerPort = 0;
    bool _originated = false;
    bool _monitor = false;
    bool _trunk = false;
    unsigned _trunkChannel = 0;
    time_t _connectedAt = 0;
    time_t _keyAt = 0;
    time_t _unkeyAt = 0;
    Mode _mode = Mode::NORMAL;
    // The listen channel: joined once its prompt has been played (until then
    // the caller hears only the prompt)
    bool _listenJoined = false;
    bool _listenPromptDone = false;
    uint64_t _listenEnterMs = 0;
    // The real time echo: echoing once its prompt has been played
    bool _echoLive = false;
    bool _echoPromptDone = false;
    uint64_t _echoEnterMs = 0;
    // The jitter buffer margin that this call has outside the echo (0: bypass)
    unsigned _jbMarginMs = 0;
    void _applyJitterBuffer();
    bool _permanent = false;
    uint64_t _callStartMs = 0;
    // Set this to zero for non max-duration
    uint64_t _callMaxDurationMs = 0;

    BridgeIn _bridgeIn;
    BridgeOut _bridgeOut;

    // The audio waiting to be sent to the caller in PCM16 48K format.
    std::queue<PCM16Frame> _playQueue;
    // What is said to this caller only (the play queue) is heard instead of the
    // conference, not over it. How many frames at the front of the queue are the
    // exception (see playFramesOver()):
    size_t _overFrames = 0;
    // A message is being played, and when its last frame so far was
    bool _inMessage = false;
    uint64_t _messageLastMs = 0;
    // holdForGreeting(): when the greeting is due (0: not waiting for one)
    uint64_t _holdDueMs = 0;
    bool _holdConference(uint64_t now) const;
    // Audio waiting to be put on the play queue (see scheduleAudio())
    const std::vector<PCM16Frame>* _scheduledAudio = nullptr;
    uint64_t _scheduledAudioMs = 0;

    // Used to gather DTMF symbols from the peer
    std::string _dtmfAccumulator;
    // Commands that are complete, carried out at the next tick
    std::vector<std::string> _dtmfCommands;
    // Command mode (*4, only the radio): the node that the digits go to, until #
    std::string _commandNode;
    // The tone about it, once no more digits come (the programs with a radio have no speech).
    // 0: none
    unsigned _commandToneHz = 0;
    // The radio speaks: what waits to be said, and how loud what is said now is (it is 
    // ducked while someone talks)
    struct Waiting { std::string text; bool news = false; };
    std::deque<Waiting> _sayWaiting;
    void _sayLater(const std::string& text, bool news);
    // When speech was asked for last
    uint64_t _ttsAskedMs = 0;
    unsigned _messagesWaiting() const;
    float _speechGain = 1.0f;
    uint64_t _conferenceMs = 0;
    bool _isSpeakingRadio() const;
    void _sayTick();
    void _mixSpeech(int16_t* speech, const int16_t* conference, bool talking, uint64_t nowMs);
    // What is said instead of the tone, when the radio speaks
    std::string _commandSay;
    unsigned _commandToneMs = 0;
    bool _isRadio() const;
    void _commandMode(const std::string& node);
    // The last time a DTMF symbol was received
    uint64_t _lastDtmfRxMs;

    // The latest list of linked nodes received from this call's peer.
    std::string _linkReport;
    std::string _linkReportOthers;
    // The last time the link report changed
    uint64_t _linkReportChangeMs;

    // The latest input talker ID asserted by this call's peer.
    std::string _talkerId;
    // The last time the input talker ID changed
    uint64_t _talkerIdChangeMs;

    // The most recent output talker ID that has been asserted.
    std::string _outputTalkerId;

    // The latest keyed node number reported by this call's peer.
    std::string _keyedNode;
    // The last time the keyed node changed
    uint64_t _keyedNodeChangeMs;

    // Audio levels
    int _rx0Db = 0;
    int _rx1Db = 0;
    int _tx0Db = 0;
    int _tx1Db = 0;

    void _processTTSAudio(const Message& msg);
    void _requestTTS(Message::Type type, const char* arg, unsigned preSilenceMs, 
        unsigned postSilenceMs, const std::string& language = "", const std::string& tag = "",
        const std::string& fallback = "");
    // The parrot's words in the caller's language: the summary to say them
    // from, and the language and tag that go with them (the English summary, 
    // and English, if there's no translation for the caller's language)
    ParrotSummary& _speechSummary(std::string& language, std::string& tag);
    // Like requestTTS (the parrot's speak delay), in a language, with what to
    // say in English instead if it can't be had in that language
    void _requestSpeech(const std::string& text, const std::string& language,
        const std::string& tag, const std::string& english);
    void _signalTalker();
    void _forceEnd();

    // ----- Normal Mode Related ----------------------------------------------
    
    void _enterNormalMode();
    void _processDtmfCommand(const std::string& cmd);
    void _permanentLinkCommand(unsigned f, const std::string& node);
    void _processNormalAudio(const Message& msg);
    void _normalOneSecTick();

    // This is the call's contribution to the conference when in normal mode.
    // IMPORTANT: All of the signaling has been handled ahead of this point
    // so _stageIn will either be silence or audio.  
    int16_t _stageIn[BLOCK_SIZE_48K];
    // Indicates whether any input was provided during this tick
    bool _stageInSet = false;
    // Nothing but zeros in _stageIn
    bool _stageInSilent = false;

    // Used to identify the trailing edge of output generation so that we 
    // can make an UNKEY at the right time.
    bool _lastCycleGeneratedOutput = false;
    // For the node's own radio: whether what it plays ends with a station that was 
    // talking, which decides about its courtesy tone (see PLAY_END)
    void _playEndTick(bool output, bool voice);
    bool _talking = false;
    // The last ones that were
    std::vector<const BridgeCall*> _talkers;
    bool _outputVoice = false;
    bool _awaitUnkey = false;
    // Frames sent in the current transmission (GSM calls send whole packets of 4)
    unsigned _outFramesInSpurt = 0;

    // ----- Parrot Listen Channel Related -------------------------------------

    void _enterListenMode();
    void _leaveListenMode();
    void _processListenAudio(const Message& msg);

    // ----- Parrot Real Time Echo Related ---------------------------------------

    void _enterEchoMode();
    void _leaveEchoMode();
    // Back to the parrot (the jitter buffer and squelch trim as they were)
    void _endEcho();
    void _processEchoAudio(const Message& msg);
    void _echoOneSecTick();
    // Says a block of the parrot summary (in the caller's language)
    // @returns false if it says nothing
    bool _sayParrotBlock(const char* block);
    // What the greeting.* blocks of the summary file can use
    ParrotSummary::Values _greetingValues() const;
    // DTMF 5: says the version that the caller's node reports to the stats server
    void _sayVersion();

    // What a PARROT call sent to its caller this tick (playback, prompts), 
    // and what its caller sent in (live). Used to feed the listen channel.
    int16_t _lastOutput[BLOCK_SIZE_48K];
    bool _lastOutputSet = false;
    int16_t _parrotLiveIn[BLOCK_SIZE_48K];
    bool _parrotLiveInSet = false;

    // ----- Tone Mode Related ------------------------------------------------

    void _toneAudioRateTick(uint32_t tickMs);

    bool _toneActive = false;
    float _toneOmega;
    float _tonePhi;
    float _toneLevel;

    // The calibration tone (DTMF 4, again to stop it): made as it is played, a
    // block or two ahead, so that it can be stopped at once (with a short fade)
    bool _calTone = false;
    bool _calToneStopping = false;
    uint64_t _calToneStartMs = 0;
    double _calTonePhase = 0;
    unsigned _calToneSamples = 0;
    void _startCalTone();
    void _calToneTick();
    void _stopCalTone(bool now);

    // ----- Parrot Mode Related ----------------------------------------------

    void _enterParrotMode();
    // The parrot by a command (*76): # or *76 again goes back to the conference
    bool _parrotByCommand = false;
    // What the call had before it
    uint32_t _parrotSavedMaxMs = 0;
    // The start of a *76 in the parrot, and when its last digit came
    std::string _parrotKeys;
    uint64_t _parrotKeysMs = 0;
    // Speech that was asked for in the parrot and isn't wanted any more
    unsigned _ttsDiscard = 0;
    bool _parrotExitKey(char symbol);
    void _leaveParrotMode();
    void _processParrotAudio(const Message& msg);
    void _parrotAudioRateTick(uint32_t tickMs);
    void _parrotOneSecTick();
    void _processParrotTTS_END(const Message& msg);

    void _loadSilence(unsigned ticks, std::queue<PCM16Frame>& queue) const;
    void _loadAudio(const std::vector<PCM16Frame>& audio, std::queue<PCM16Frame>& queue) const;
    void _loadSweep(std::queue<PCM16Frame>& queue);
    void _loadCw(float amp, float hz, unsigned ticks, std::queue<PCM16Frame>& queue);
    void _loadWhite(float amp, unsigned ticks, std::queue<PCM16Frame>& queue) const;

    /**
     * Puts one 16K LE frame onto the queue provided
     */
    void _loadAudioMessage(const Message& msg, std::queue<PCM16Frame>& queue) const;

    // The start of the parrot session, used to manage session timeout
    //uint64_t _parrotStartMs = 0;

    // Last time the parrot received audio. Used to detect end of 
    // transmission.
    uint32_t _lastAudioRxMs = 0;

    // The audio captured from the caller
    std::queue<PCM16Frame> _captureQueue;
    unsigned _captureQueueDepth = 0;

    // What is played back after a recording (see ParrotSummary): the pieces in order,
    // the speech that the TTS made for each of those that is text, and how many are
    // done. The pieces go on the play queue in order as soon as each is ready (the 
    // recording and the level sounds right away, the speech when it has been made), 
    // so the speech is made while what comes before it plays. While a piece's 
    // speech isn't there yet the transmission goes on with silence (no gap for the
    // radios to unkey in).
    std::vector<ParrotSummary::Piece> _summaryPieces;
    std::vector<std::vector<PCM16Frame>> _summarySpeech;
    unsigned _summarySpeechDone = 0;
    bool _summaryActive = false;
    size_t _summaryNext = 0;
    unsigned _summaryTextIx = 0;
    std::vector<PCM16Frame> _summaryRecording;
    // The level sounds, in the order of their pieces
    std::vector<std::vector<PCM16Frame>> _summaryLevelAudio;
    unsigned _summaryLevelIx = 0;
    uint64_t _summaryWaitMs = 0;
    bool _summaryGiveUp = false;
    bool _summaryCallerTalking = false;
    // When the talker changes between the parrot and the caller while that plays 
    // (the frame it happens at, and whether it is the caller)
    std::vector<std::pair<unsigned, bool>> _summaryTalkerEvents;
    unsigned _summaryTalkerEventIx = 0;
    // The frames of the summary put on the play queue so far
    unsigned _summaryFramesTotal = 0;
    void _startSummary();
    void _feedSummary();
    void _summaryPush(const PCM16Frame& f) { _playQueue.push(f); _summaryFramesTotal++; }
    void _stopSummary();
    void _loadSilenceMs(unsigned ms, std::queue<PCM16Frame>& queue) const;
    void _applySquelchTrim();

    // The archive of what this caller sends to the parrot (see Bridge::setParrotArchive):
    // each transmission whole, as it came (silence too)
    void _archiveFrame(const int16_t* pcm, unsigned samples, unsigned sampleRate, bool silent);
    void _archiveClose();
    uint32_t _archiveId = 0;

    // The transmission coming in to the parrot: frames arriving from a key (or a
    // pause in the frames) to an unkey (or the frames stopping), whether there is 
    // any sound in them or not. A radio with no audio still sends frames. The 
    // recording, its length, and the archive follow it.
    void _txTick();
    void _txStart(uint64_t firstMs, uint64_t unkeyMs);
    void _txEnd(const char* why);
    void _startRecording();
    bool _tx = false;
    // After a transmission that ended while frames kept coming (ex: a station that
    // sends silence all the time), a new one needs a pause in them, or sound
    bool _txNeedsGap = false;
    bool _txHadVad = false;
    uint64_t _txStartMs = 0;
    uint64_t _txEndMs = 0;
    uint64_t _txStartUnkeyMs = 0;
    uint64_t _txLastVadMs = 0;
    // The recording: how long the transmission was, and the first frame with sound
    // (where the playback starts)
    uint64_t _recordLengthMs = 0;
    int _captureFirstVad = -1;
    // After the unkey: the end of the transmission is still coming out of the
    // jitter buffer, and it is recorded too
    bool _recordDraining = false;

    enum ParrotState {
        NONE,
        ACTIVE,
        CONNECTED,
        WAITING_FOR_NET_TEST,
        GREETING_0,
        TTS_GREETING_0,
        PLAYING_GREETING_0,
        GREETING_1,
        TTS_GREETING_1,
        PLAYING_GREETING_1,
        WAITING_FOR_RECORD,
        RECORDING,
        PAUSE_AFTER_RECORD,
        TTS_AFTER_RECORD,
        PLAYING_AFTER_RECORD,
        TTS_GOODBYE,
        PLAYING_GOODBYE,
        TIMEDOUT
    };

    ParrotState _parrotState = ParrotState::NONE;
    uint32_t _parrotStateStartMs = 0;
    uint32_t _lastUnkeyProcessedMs = 0;

    // Stats: is a transmission from this call in progress, when did it start, 
    // and up to what time has it been counted.
    bool _statsKeyed = false;
    uint64_t _statsKeyStartMs = 0;
    RxTimeout _rxTimeout = RxTimeout::NONE;
    // Bridging check: when it was warned (0: not) and what it is bringing in
    uint64_t _bridgeWarnedMs = 0;
    std::string _bridgeNodes;
    // Loop check: since when it makes a loop (0: it doesn't), and when it was told
    // that it is being dropped
    uint64_t _loopSinceMs = 0;
    uint64_t _loopToldMs = 0;
    // Noise check: the transmissions that were muted for noise, when the last one was, and
    // what is left to say to it (an empty one: play the noise)
    unsigned _noiseStrikes = 0;
    uint64_t _noiseMs = 0;
    bool _noiseUnkeyed = false;
    bool _noiseTelling = false;
    // It is dropped after that. (If not it is only a warning, and it can be heard and hears 
    // the others as always.)
    bool _noiseDropping = false;
    // The most nodes that were behind it, and the strike that it was last warned for
    unsigned _noiseBehind = 0, _noiseWarned = 0;
    bool _connectLogged = false;
    bool _noiseTold = false;
    uint64_t _noiseTellingMs = 0;
    std::deque<std::string> _noiseSteps;
    void _noiseTick();
    void _applyNoiseCheck();
    bool _rxMuted = false;
    // Not heard during a broadcast (and the log has said so for this transmission)
    bool _bcMuted = false;
    bool _bcMutedTold = false;
    uint64_t _rxTimeoutMs = 0;
    // TTS requests whose end hasn't come back yet
    unsigned _ttsOutstanding = 0;
    uint64_t _statsAccountedMs = 0;
    void _statsEnd(StatsCounters& stats);
    void _countCommand(const std::string& command);
    Poker::Result _netTestResult;
    // The language the caller is spoken to in ("en"), and the tag that goes in
    // front of what is said ("[Australian accent]"), from their call sign and
    // what the speech can say
    std::string _language;
    std::string _languageTag;
    static constexpr const char* PARROT_TALKER_ID = "ASL Parrot";
    // The talker ID is captured at the end of the recording period
    std::string _recordedTalkerId;

    // ----- Program Mode Related ---------------------------------------------

    enum ProgramState {
        PROGRAM_INIT,
        PROGRAM_PRE,
        PROGRAM_TTS,
        PROGRAM_PLAY,
        PROGRAM_PAUSED,
        PROGRAM_ERROR,
        PROGRAM_ERROR_TTS,
        PROGRAM_ERROR_PLAY,
        PROGRAM_DONE
    };

public:

    struct ProgramStep {
        enum StepType { 
            /** 
             * Plays a file
             */
            FILE, 
            /** 
             * Speaks a phrase (TTS)
             */
            TTS, 
            /** 
             * Pauses (silent, unkeyed)
             */
            PAUSE 
        } type;
        // When type=FILE this contains the name of the file.
        // When type=TTS this contains the text to speak.
        std::string arg0;
        // Only relevant for type=PAUSE
        unsigned intervalMs;
    };

private:

    ProgramState _programState = ProgramState::PROGRAM_INIT;
    uint64_t _programStateStartMs = 0;
    std::vector<ProgramStep> _programSteps;
    unsigned _programStepPtr = 0;
    uint64_t _programPauseIntervalMs = 0;

    void _programSetState(ProgramState state);
    void _enterProgramMode();
    void _programAudioRateTick(uint32_t tickMs);
    void _processProgramTTS_END();
};

    }
}
