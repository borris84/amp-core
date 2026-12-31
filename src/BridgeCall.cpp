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
#include <fstream>
#include <algorithm>
#include <string> 
#include <random>
#include <sstream>

#include <atomic>

#include "kc1fsz-tools/Common.h"
#include "kc1fsz-tools/fixed_math.h"

#include "Message.h"
#include "TTSCancel.h"
#include "BridgeCall.h"
#include "Utf8.h"
#include "Poker.h"
#include "Bridge.h"
#include "LinkList.h"
#include "ProgramUtils.h"
#include "LineParrot.h"

// The duration of silence after which the parrot decides the 
// recording should be ended.
#define PARROT_RECORD_TIMEOUT_MS (5000)

// The amount of time that must pass before a call is no longer considered
// a commander (and therefore, will stop receiving status messages)
#define COMMANDER_TIMEOUT_MS (30 * 1000)

// The number of milliseconds of inactivity before a DTMF command tring is 
// considered complete.
#define DTMF_WINDOW_MS (2500)

// The duration of a parrot session

// How long the greeting waits for the network test
static const int NET_TEST_TIMEOUT_MS = 5000;
// _netTestResult.code: no test (ex: no AMP_NET_TEST_BIND_ADDR4, an app), and no
// answer from the test in time (not codes that Poker gives)
static const int NET_TEST_NOT_DONE = -99;
static const int NET_TEST_TIMED_OUT = -98;

// How long we wait between the initial greeting and the second greeting.
// In theory, this is enough time to get past any telemetry that is happening.
#define PARROT_GREETING_PAUSE_MS (3500)
// The same for a node's own parrot (*76), which has no initial greeting
#define PARROT_COMMAND_PAUSE_MS (250)

// The largest number of nodes that the telemetry will read out.
// Needs to be limited to prevent overload of TTS.
#define MAX_TELEMETRY_NODE_COUNT (4)

#define PROGRAM_PRE_INTERVAL_MS 500
#define PROGRAM_POST_INTERVAL_MS 500

using namespace std;

namespace kc1fsz {

    namespace amp {

// 1. Seed the random number engine.
// std::random_device provides a non-deterministic source of randomness (hardware entropy) 
// to seed the PRNG differently each time the program runs.
// These things are used in global space because of large stack consumption
static std::random_device rd;
static std::mt19937 gen(rd());
// A vector that holds 5 seconds of pre-made white noise
static std::vector<PCM16Frame> whiteNoise;

void BridgeCall::initializeWhiteNoise() {

    if (!whiteNoise.empty())
        return;

    // Generates float values in the range [-1.0, 1.0).
    std::uniform_real_distribution<float> dist(-1.0f, 1.0f);
    float amp = 0.5;
    unsigned ticks = 5 * 1000 / 20;

    int16_t data[BLOCK_SIZE_48K];
    for (unsigned k = 0; k < ticks; k++) {
        for (unsigned i = 0; i < BLOCK_SIZE_48K; i++) {
            // We're using a continuous phase here to avoid glitches during 
            // frequency changes
            data[i] = (amp * dist(gen) * 32767.0f);
        }
        // Pass into the output pipeline for transcoding, etc.
        whiteNoise.push_back(PCM16Frame(data, BLOCK_SIZE_48K));
    }
}

BridgeCall::BridgeCall() {
    // The last stage of the BridgeIn pipeline drops the message 
    // into (a) the input staging area in NORMAL mode or (b) the 
    // parrot system in PARROT mode.
    _bridgeIn.setSink([this](const Message& msg) {
        if (_mode == Mode::NORMAL) {
            if (msg.getType() == Message::Type::AUDIO)
                _processNormalAudio(msg);
            else
                assert(false);
        } else if (_mode == Mode::PARROT) {
            if (msg.getType() == Message::Type::AUDIO)
                _processParrotAudio(msg);
            else 
                assert(false);
        } else if (_mode == Mode::LISTEN) {
            if (msg.getType() == Message::Type::AUDIO)
                _processListenAudio(msg);
        } else if (_mode == Mode::ECHO) {
            if (msg.getType() == Message::Type::AUDIO)
                _processEchoAudio(msg);
        } else if (_mode == Mode::TONE) {
            // No input in tone mode
        } else if (_mode == Mode::PROGRAM) {
            // Ignore audio in program mode
        } else {
            assert(false);
        }
    });
    // The last stage of the BridgeOut pipeline passes the message
    // out to the sink message bus.
    _bridgeOut.setSink([this](const Message& msg) {
        _sink->consume(msg);
    });
}

void BridgeCall::init(Bridge* bridge, Log* log, Log* traceLog, Clock* clock, 
    MessageConsumer* sink, 
    unsigned bridgeLineId, unsigned bridgeCallId, 
    unsigned ttsLineId, unsigned netTestLineId, const char* netTestBindAddr) {
    _bridge = bridge;
    _log = log;
    _traceLog = traceLog;
    _clock = clock;
    _sink = sink;
    _bridgeLineId = bridgeLineId;
    _bridgeCallId = bridgeCallId;
    _ttsLineId = ttsLineId;
    _netTestLineId = netTestLineId;
    if (netTestBindAddr)
        _netTestBindAddr = netTestBindAddr;
    else 
        _netTestBindAddr.clear();
    _bridgeIn.init(_log, _traceLog, _clock);
    _bridgeIn.setNativeTap([this](const int16_t* pcm, unsigned n, unsigned rate, bool silent) {
        _archiveFrame(pcm, n, rate, silent);
    });
    _bridgeIn.setPlainTap([this](const int16_t* pcm48k) {
        if (_bridge->_callAudio)
            _bridge->_callAudio->callAudio(this, _remoteNodeNumber.c_str(), pcm48k);
    });
    _bridgeIn.setDtmfMutedTap([this](char digit) {
        _log->info("%s sent DTMF %c, muted until it stops transmitting", 
            _remoteNodeNumber.c_str(), digit);
    });
    _bridgeIn.setNoiseMutedTap([this](amp::NoiseDetector::Kind kind) { 
        _bridge->_noiseHeard(*this, kind == amp::NoiseDetector::Kind::BUZZ); 
    });
    _bridgeOut.init(_log, _clock);
}

// A transmission with no explicit unkey is over after this long without audio
#define STATS_HANG_MS (300)

void BridgeCall::statsTick(StatsCounters& stats) {
    // Transmitting means audio is arriving, and the far end hasn't said that
    // it unkeyed (ASL nodes do, others just stop sending).
    const uint64_t lastAudio = _bridgeIn.getLastAudioMs();
    const bool active = lastAudio != 0 &&
        !_clock->isPastWindow(lastAudio, STATS_HANG_MS) &&
        lastAudio > _bridgeIn.getLastUnkeyMs();
    if (active && !_statsKeyed) {
        _statsKeyed = true;
        _keyAt = time(nullptr);
        _statsKeyStartMs = lastAudio;
        // The first frame
        _statsAccountedMs = _statsKeyStartMs;
        stats.keyup(time(nullptr));
        stats.addTxMs(BLOCK_PERIOD_MS);
    } 
    else if (active) {
        // Count the time as it goes so a long transmission shows up while 
        // it is happening
        if (lastAudio > _statsAccountedMs) {
            stats.addTxMs(lastAudio - _statsAccountedMs);
            _statsAccountedMs = lastAudio;
        }
    }
    else if (_statsKeyed) {
        _statsEnd(stats);
    }
}

void BridgeCall::_statsEnd(StatsCounters& stats) {
    const uint64_t last = _bridgeIn.getLastAudioMs();
    if (last > _statsAccountedMs)
        stats.addTxMs(last - _statsAccountedMs);
    const uint64_t duration = (last > _statsKeyStartMs ? last - _statsKeyStartMs : 0) 
        + BLOCK_PERIOD_MS;
    stats.unkey(time(nullptr), duration);
    _unkeyAt = time(nullptr);
    _statsKeyed = false;
}

void BridgeCall::_countCommand(const std::string& command) {
    if (_bridge && _bridge->_stats)
        _bridge->_stats->addExecdCommand(command.c_str());
}

// The archive: each transmission to the parrot (see _txTick), whole and as it 
// came, silence included, so that what the caller sent can be checked later.
void BridgeCall::_archiveFrame(const int16_t* pcm, unsigned samples, unsigned, bool) {
    if (_archiveId == 0 || !_bridge || !_bridge->_archive)
        return;
    _bridge->_archive->write(_archiveId, pcm, samples);
}

// A transmission is frames arriving that aren't after an unkey, with no pause
// in them longer than this
#define TX_GAP_MS (300)
// The most that a recording waits after the unkey for the end of the transmission
// to come out of the jitter buffer
#define RECORD_DRAIN_MAX_MS (2000)
// A transmission longer than this is ended (a stuck key)
#define TX_MAX_MS (10 * 60 * 1000)

void BridgeCall::_txTick() {
    if (_mode != Mode::PARROT) {
        _bridgeIn.setDropSilentFrames(true);
        if (_tx)
            _txEnd(nullptr);
        return;
    }
    // (the parrot hears silence too)
    _bridgeIn.setDropSilentFrames(false);
    const uint64_t now = _clock->timeMs();
    const uint64_t lastArr = _bridgeIn.getLastAudioMs();
    const uint64_t unkey = _bridgeIn.getLastUnkeyMs();
    const bool arriving = lastArr != 0 && now <= lastArr + TX_GAP_MS && lastArr > unkey;
    if (!arriving)
        _txNeedsGap = false;
    if (!_tx) {
        if (arriving && (!_txNeedsGap || _txLastVadMs > _txEndMs))
            _txStart(lastArr, unkey);
        return;
    }
    if (unkey > _txStartUnkeyMs && now >= unkey + 250)
        _txEnd("UNKEY");
    else if (now > lastArr + TX_GAP_MS)
        _txEnd("the audio stopped");
    // Frames still coming, but no sound for a while: after sound (an app that
    // keeps sending), or from a station that has never unkeyed (one that sends
    // silence all the time). A node that unkeys is waited for, sound or not.
    else if ((_txHadVad || unkey == 0) && 
        now > std::max(_txLastVadMs, _txStartMs) + PARROT_RECORD_TIMEOUT_MS) {
        _txNeedsGap = true;
        _txEnd("Long silence");
    }
    else if (now > _txStartMs + TX_MAX_MS) {
        // A stuck key: this is the parrot's time-out timer, and what is counted
        // as a timeout in the stats (as app_rpt does)
        if (_bridge->_stats)
            _bridge->_stats->addTimeout();
        _txNeedsGap = true;
        _txEnd("too long");
    }
}

void BridgeCall::_txStart(uint64_t firstMs, uint64_t unkeyMs) {
    _tx = true;
    _txStartMs = firstMs;
    _txStartUnkeyMs = unkeyMs;
    _txHadVad = false;
    // The archive: from the first frame
    if (_bridge && _bridge->_archive && _active) {
        const unsigned rate = codecSampleRate(_bridgeIn.getCodec());
        if (rate)
            // The node number, or the call sign if this is an app
            _archiveId = _bridge->_archive->open(_remoteNodeNumber, rate);
    }
    if (_parrotState == ParrotState::WAITING_FOR_RECORD)
        _startRecording();
}

void BridgeCall::_startRecording() {
    _log->info("Record start");
    _recordStartMs = _clock->timeMs();
    _parrotState = ParrotState::RECORDING;
    _parrotStateStartMs = _clock->time();
    _captureQueue = std::queue<PCM16Frame>();
    _captureQueueDepth = 0;
    _captureFirstVad = -1;
    _recordDraining = false;
}

void BridgeCall::_txEnd(const char* why) {
    _tx = false;
    _txEndMs = _bridgeIn.getLastAudioMs();
    _archiveClose();
    if (why && _parrotState == ParrotState::RECORDING) {
        // How long it was: from when the recording started to the last frame
        _recordLengthMs = (_txEndMs > _recordStartMs ? _txEndMs - _recordStartMs : 0) + BLOCK_PERIOD_MS;
        _log->info("Record end (%s, %u ms)", why, (unsigned)_recordLengthMs);
        // The unkey (and the last frame) is when it arrived: the jitter buffer
        // still has the end of it (ex: a squelch tail), which is played back too. 
        // (Not when the far end is still sending: a long silence, too long.)
        _recordDraining = _bridgeIn.isPlayoutPending() &&
            (strcmp(why, "UNKEY") == 0 || strcmp(why, "the audio stopped") == 0);
        _parrotState = ParrotState::PAUSE_AFTER_RECORD;
        _parrotStateStartMs = _clock->time();
    }
}

void BridgeCall::_archiveClose() {
    if (_archiveId != 0 && _bridge && _bridge->_archive)
        _bridge->_archive->close(_archiveId);
    _archiveId = 0;
}

void BridgeCall::reset() {

    // Speech asked for and not made yet isn't wanted now
    if (_active && _sessionCallId != 0)
        TTSCancel::cancel(_sessionCallId);

    _archiveClose();

    if (_connectLogged && _bridge)
        _bridge->_connectEvent(*this, false);
    _connectLogged = false;

    // A call that ends in mid-transmission still counts
    if (_statsKeyed) {
        if (_bridge && _bridge->_stats)
            _statsEnd(*_bridge->_stats);
        _statsKeyed = false;
    }

    _active = false;
    _channel = 0;
    _mode = Mode::NORMAL;
    _lineId = 0;  
    _callId = 0; 
    _lastAudioRxMs = 0;
    _tx = false;
    _txNeedsGap = false;
    _txHadVad = false;
    _txStartMs = _txEndMs = _txStartUnkeyMs = _txLastVadMs = 0;
    _recordLengthMs = 0;
    _captureFirstVad = -1;
    _calTone = _calToneStopping = false;
    _echoLive = _echoPromptDone = false;
    _echo = false;
    // Default to scale of 1 in q11 format
    _echoScale = 2048;
    _sourceAddrValidated = false;
    _appClient = false;
    _backdoor = false;
    _peerIp.clear();
    _peerPort = 0;
    _originated = false;
    _monitor = false;
    _rxTimeout = RxTimeout::NONE;
    _rxMuted = false;
    _bcMuted = false;
    _bcMutedTold = false;
    _rxTimeoutMs = 0;
    _noiseStrikes = 0;
    _noiseMs = 0;
    _noiseUnkeyed = _noiseTelling = _noiseDropping = _noiseTold = false;
    _noiseBehind = _noiseWarned = 0;
    _noiseTellingMs = 0;
    _noiseSteps.clear();
    _bridgeWarnedMs = 0;
    _bridgeNodes.clear();
    _loopSinceMs = 0;
    _loopToldMs = 0;
    _ttsOutstanding = 0;
    _ttsDiscard = 0;
    _parrotByCommand = false;
    _parrotKeys.clear();
    _overFrames = 0;
    _sayWaiting.clear();
    _speechGain = 1.0f;
    _conferenceMs = 0;
    _inMessage = false;
    _messageLastMs = 0;
    _holdDueMs = 0;
    _trunk = false;
    _trunkChannel = 0;
    _keyAt = 0;
    _unkeyAt = 0;
    _permanent = false;
    _callStartMs = 0;
    _callMaxDurationMs = 0;

    _bridgeIn.reset();
    _bridgeOut.reset();

    _toneActive = false;
    _toneOmega = 0;
    _tonePhi = 0;
    _toneLevel = 0;

    _captureQueue = std::queue<PCM16Frame>();
    _captureQueueDepth = 0;
    _playQueue = std::queue<PCM16Frame>();
    _scheduledAudio = nullptr;
    _scheduledAudioMs = 0;
    _parrotState = ParrotState::NONE;
    _parrotStateStartMs = 0;
    _lastUnkeyProcessedMs = 0;
    _summaryPieces.clear();
    _stopSummary();
    _summaryTalkerEvents.clear();
    _summaryTalkerEventIx = 0;
    _summaryFramesTotal = 0;

    _stageInSet = false;
    _lastOutputSet = false;
    _parrotLiveInSet = false;
    _talking = _outputVoice = _awaitUnkey = false;
    _talkers.clear();
    _lastCycleGeneratedOutput = false;
    _outFramesInSpurt = 0;

    _dtmfAccumulator.clear();
    _dtmfCommands.clear();
    _commandNode.clear();
    _commandToneHz = 0;
    _lastDtmfRxMs = 0;
    _linkReport.clear();
    _linkReportOthers.clear();
    _linkReportChangeMs = 0;
    _talkerId.clear();
    _talkerIdChangeMs = 0;
    _outputTalkerId.clear();
    _keyedNode.clear();
    _keyedNodeChangeMs = 0;

    _rx0Db = -99;
    _tx0Db = -99;
    _rx1Db = -99;
    _tx1Db = -99;
}

void BridgeCall::setup(unsigned lineId, unsigned callId, uint32_t startMs, CODECType codec,
    bool bypassJitterBuffer, bool echo, int16_t echoScaleQ11,
    bool sourceAddrValidated, Mode initialMode,
    const char* remoteNodeNumber, bool permanent, bool useKerchunkFilter,
    unsigned kerchunkFilterEvaluationIntervalMs) {

    _active = true;
    _lineId = lineId;  
    _callId = callId; 
    // (above the place numbers, which start at 2; never used again)
    static std::atomic<unsigned> nextSessionCallId(0x10000);
    _sessionCallId = nextSessionCallId++;
    _remoteNodeNumber = remoteNodeNumber;
    _language.clear();
    _languageTag.clear();
    _bridgeIn.setTrimMs(0);
    _bridgeIn.setFilter(nullptr);
    _bridgeIn.setEmphasis(EmphasisKind::NONE);
    // (a node with a squelch trim has it from its first transmission)
    _applySquelchTrim();
    _callStartMs = _clock->timeMs();
    _callMaxDurationMs = 0;
    _lastAudioRxMs = 0;
    _tx = false;
    _txNeedsGap = false;
    _txHadVad = false;
    _txStartMs = _txEndMs = _txStartUnkeyMs = _txLastVadMs = 0;
    _recordLengthMs = 0;
    _captureFirstVad = -1;
    _calTone = _calToneStopping = false;

    _echoLive = _echoPromptDone = false;

    _bridgeIn.setCodec(codec);
    _jbMarginMs = bypassJitterBuffer ? 0 : _bridge->_jbMaxMs;
    _applyJitterBuffer();
    _bridgeIn.setStartTime(startMs);
    _bridgeOut.setCodec(codec);

    _echo = echo;
    _echoScale = echoScaleQ11;
    _sourceAddrValidated = sourceAddrValidated;
    _permanent = permanent;
    _connectedAt = time(nullptr);

    _bridgeIn.setKerchunkFilterEnabled(useKerchunkFilter);
    _bridgeIn.setKerchunkFilterEvaluationIntervalMs(kerchunkFilterEvaluationIntervalMs);

    if (initialMode == Mode::PARROT) {
        _enterParrotMode();
        // Zero means no limit
        if (!permanent)
            _callMaxDurationMs = _bridge->_parrotSessionLimitMs;
    }
    else if (initialMode == Mode::PROGRAM)
        _enterProgramMode();
    else if (initialMode == Mode::NORMAL)
        _enterNormalMode();
    else 
        _mode = initialMode;
}

void BridgeCall::_forceEnd() {
    // Request to have the call killed on the IAX side
    MessageEmpty msg(Message::Type::SIGNAL, Message::SignalType::CALL_TERMINATE, 
        0, 0);
    msg.setSource(LINE_ID, CALL_ID);
    msg.setDest(_lineId, _callId);
    _bridgeOut.consume(msg);
    // Reset this bridge session
    reset();
}

void BridgeCall::_enterNormalMode() {
    _mode = Mode::NORMAL;
}

bool BridgeCall::isRecentCommander() const {
    return _clock->isInWindow(_lastDtmfRxMs, COMMANDER_TIMEOUT_MS);
}

uint64_t BridgeCall::getStatusDocStampMs() const {
    // The idea here is to find the maximum time that anything 
    // has changed.
    uint64_t ms = _bridgeIn.getActiveStatusChangedMs();
    ms = max(ms, _linkReportChangeMs);
    ms = max(ms, _talkerIdChangeMs);
    ms = max(ms, _keyedNodeChangeMs);
    return ms;
}

json BridgeCall::getStatusDoc() const {

    json o2;

    // Static
    o2["lineId"] = _lineId;
    o2["callId"] = _callId;
    o2["remoteNode"] = _remoteNodeNumber;
    o2["permanent"] = _permanent;
    o2["channel"] = _channel;

    // Dynamic
    o2["rxActive"] = _bridgeIn.isActiveRecently();
    o2["talkerid"] = _talkerId;

    // Build the connection list
    auto b = json::array();
    if (!_linkReport.empty()) {
        unsigned bLen = 0;
        unsigned bLimit = 30;
        // Link report is comma-delimited
        std::istringstream tokenStream(_linkReport);
        string token;
        while (std::getline(tokenStream, token, ',')) {
            trim(token);
            if (token.empty())
                continue;
            // Check to see if limit was exceeded
            if (bLen == bLimit) {
                o2["connectionsLimited"] = true;
                break;
            }
            // Clear off the prefixes. Two important things to note here:
            // 1. This document mentions three valid prefixes: 
            //    https://wiki.allstarlink.org/wiki/IAX_Text_Protocol#Status
            // 2. When connected to the ECR I noticed this link line:
            //    L T521191,T45192,T64746,T633233,KE8VKY,T457030,T56999,T618282,
            //    T648770,TK4GDS,T67151,T29734,T29719,T63005
            //    (Notice that some of these things appear to be callsigns)
            if (token.starts_with("T") || token.starts_with("R") ||
                token.starts_with("C")) {
                token = token.substr(1);
            }
            // Add to list
            json o3;
            o3["node"] = token;
            o3["keyed"] = (token == _keyedNode);
            b.push_back(o3);
            bLen++;
        }
    }
    o2["connections"] = b;

    return o2;
}

bool BridgeCall::hasAudioLevels() const {
    // At the moment, the radio is the hard-coded source of audio level
    // information.
    // #### TODO: Improve this logic
    return _remoteNodeNumber.starts_with("radio");
}

json BridgeCall::getLevelsDoc() const {
    json o;
    o["usb-rx-meter"] = _rx0Db;
    o["usb-tx-meter"] = _tx0Db;
    o["net-rx-meter"] = _rx1Db;
    o["net-tx-meter"] = _tx1Db;
    return o;
}

void BridgeCall::consume(const Message& frame) {
    if (frame.isVoice() || 
        frame.isSignal(Message::SignalType::RADIO_UNKEY)) {
        _bridgeIn.consume(frame);       
    }
    else if (frame.getType() == Message::Type::TTS_AUDIO ||
        frame.getType() == Message::Type::TTS_END) {
        _processTTSAudio(frame);
    } 
    else if (frame.getType() == Message::Type::NET_DIAG_1_RES) {
        assert(frame.size() == sizeof(_netTestResult));
        // Too late (the greeting went on without it): it would start the
        // greeting again, whatever the parrot is doing now
        if (_parrotState != ParrotState::WAITING_FOR_NET_TEST) {
            Poker::Result late;
            memcpy(&late, frame.body(), sizeof(late));
            _log->info("Got a network diagnostic response %d too late, ignored", late.code);
        } else {
            memcpy(&_netTestResult, frame.body(), sizeof(_netTestResult));
            _log->info("Got a network diagnostic response %d", _netTestResult.code);
            _parrotState = ParrotState::GREETING_0;
            _parrotStateStartMs = _clock->time();
        }
    }
    else if (frame.isSignal(Message::SignalType::LINK_REPORT)) {
        string r((const char*)frame.body(), frame.size());
        // Only update the report if it's different from last time
        if (_linkReport != r) {
            _linkReport = r;
            LinkListBuilder others({ _bridge->_nodeNumber });
            others.addBehind('T', r);
            _linkReportOthers = others.str();
            _linkReportChangeMs = _clock->timeMs();
        }
    } 
    else if (frame.isSignal(Message::SignalType::CALL_TALKERID)) {
        string r((const char*)frame.body(), frame.size());
        // Only update the talker ID if it's different from last time
        // and if there is active audio being received on this call.
        if (_talkerId != r && _bridgeIn.isActiveRecently()) {
            _talkerId = r;
            _talkerIdChangeMs = _clock->timeMs();
        }
    } 
    // DTMF doesn't come through from other hubs over a trunk
    else if (frame.isSignal(Message::SignalType::DTMF_PRESS) && _trunk) {
    }
    else if (frame.isSignal(Message::SignalType::DTMF_PRESS)) {

        assert(frame.size() == sizeof(PayloadDtmfPress));
        PayloadDtmfPress* payload = (PayloadDtmfPress*)frame.body();
        char symbol = (char)payload->symbol;
        // (if that is on; the digit is a command as always)
        _bridgeIn.dtmfPressed(symbol);

        if (_parrotByCommand && _parrotExitKey(symbol)) {
        } else if (_mode == Mode::PARROT) {
            // Anything else stops the calibration tone
            if (_calTone && symbol != '4')
                _stopCalTone(true);
            if (symbol == '0') {
                if (_bridge->_parrotListenEnabled) {
                    _countCommand("0");
                    _log->info("Call %u/%d entering the listen channel", _lineId, _callId);
                    _enterListenMode();
                } else {
                    _log->info("Listen channel requested, but it is not enabled");
                }
            } else if (symbol == '1') {
                _countCommand("1");
                _log->info("Starting sweep");
                _loadSweep(_playQueue);
                _parrotState = ParrotState::PLAYING_AFTER_RECORD;            
            } else if (symbol == '2') {
                _countCommand("2");
                _log->info("Starting tone");
                // A 5 second tone at 440 Hz
                _loadCw(0.5, 440, 50 * 5, _playQueue);
                _parrotState = ParrotState::PLAYING_AFTER_RECORD;            
            } else if (symbol == '3') {
                _countCommand("3");
                _log->info("Generating white noise");
                for (auto it = whiteNoise.begin(); it != whiteNoise.end(); it++)
                    _playQueue.push(PCM16Frame(*it));
                _log->info("Done");
                _parrotState = ParrotState::PLAYING_AFTER_RECORD;            
            } else if (symbol == '4') {
                _countCommand("4");
                if (_calTone) {
                    if (!_calToneStopping)
                        _log->info("Calibration tone end (DTMF 4)");
                    _calToneStopping = true;
                } else
                    _startCalTone();
            } else if (symbol == '6') {
                if (_bridge->_parrotEchoEnabled) {
                    _countCommand("6");
                    _log->info("Call %u/%d entering the real time echo", _lineId, _callId);
                    _enterEchoMode();
                } else {
                    _log->info("Real time echo requested, but it is not enabled");
                }
            } else if (symbol == '5') {
                // (not while the greeting is being said: it has the version;
                // and not for an app user: an app has no stats, so nothing)
                if (_appClient) {
                    _log->info("Version asked for (DTMF 5) by an app user: nothing to say");
                } else if (!isParrotGreetingOrGoodbye()) {
                    _countCommand("5");
                    _sayVersion();
                }
            }
        } else if (_mode == Mode::LISTEN) {
            // 0 again: back to the parrot
            if (symbol == '0') {
                _log->info("Call %u/%d leaving the listen channel", _lineId, _callId);
                _leaveListenMode();
            }
        } else if (_mode == Mode::ECHO) {
            // 6 again: back to the parrot
            if (symbol == '6') {
                _log->info("Call %u/%d leaving the real time echo", _lineId, _callId);
                _leaveEchoMode();
            }
        } else if (_mode == Mode::PROGRAM) {
            if (symbol == '6') {
                _countCommand("6");
                _playQueue = std::queue<PCM16Frame>();
            }
        } else {
            _lastDtmfRxMs = _clock->timeMs();
            if (!_commandNode.empty()) {
                if (symbol == '#' || !_bridge->sendDtmf(_commandNode, string(1, symbol)).starts_with("Sent"))
                    _commandMode("");
            }
            else {
                // # after a command of the radio's: that was all of it
                if (symbol == '#' && _isRadio() && (_dtmfAccumulator.empty() || _dtmfAccumulator[0] == '*')) {
                    if (_dtmfAccumulator.size() > 1)
                        _dtmfCommands.push_back(_dtmfAccumulator);
                    _dtmfAccumulator.clear();
                    return;
                }
                if (symbol == '*') 
                    _dtmfAccumulator.clear();
                _dtmfAccumulator += symbol;
                if (_isRadio() && _bridge->isDtmfComplete(_dtmfAccumulator)) {
                    _dtmfCommands.push_back(_dtmfAccumulator);
                    _dtmfAccumulator.clear();
                }
                // *4 and a node: right away, so that what follows can go straight to it
                if (_isRadio() && _dtmfAccumulator.starts_with("*4"))
                    if (const string node = _bridge->commandNode(_dtmfAccumulator.substr(2)); !node.empty()) {
                        _dtmfAccumulator.clear();
                        _countCommand("*4");
                        _commandMode(node);
                    }
            }
        }
    } 
    else if (frame.isSignal(Message::SignalType::CALL_LEVELS)) {
        assert(frame.size() == sizeof(PayloadCallLevels));
        const PayloadCallLevels* payload = (const PayloadCallLevels*)frame.body();
        _rx0Db = payload->rx0Db;
        _tx0Db = payload->tx0Db;
        _rx1Db = payload->rx1Db;
        _tx1Db = payload->tx1Db;
    }
}

void BridgeCall::audioRateTick(uint32_t tickMs) {

    // (not where the digits come in: a command can end calls)
    if (!_dtmfCommands.empty()) {
        const vector<string> commands = std::move(_dtmfCommands);
        _dtmfCommands.clear();
        for (const string& c : commands)
            _processDtmfCommand(c);
    }

    // (before the audio of this tick is taken from the jitter buffer)
    _txTick();

    // (not a trunk: that would mute everybody on the other hub, which has its own setting)
    _bridgeIn.setDtmfMute(_bridge->_dtmfMute && _mode == Mode::NORMAL && !_trunk);
    _bridgeIn.audioRateTick(tickMs);

    _sayTick();
    _noiseTick();

    // Is scheduled audio due? It all goes on the play queue at once so that 
    // it stays in one piece if other audio (ex: TTS) is queued later.
    if (_scheduledAudio && _clock->timeMs() >= _scheduledAudioMs) {
        for (const PCM16Frame& f : *_scheduledAudio)
            _playQueue.push(f);
        _scheduledAudio = nullptr;
    }

    // The listen channel is joined once its prompt has been played (or after
    // 15 s, if the speech never comes)
    if (_mode == Mode::LISTEN && !_listenJoined &&
        ((_listenPromptDone && _playQueue.empty()) || 
         _clock->timeMs() > _listenEnterMs + 15000)) {
        _listenJoined = true;
        _log->info("Call %u/%d joined the listen channel", _lineId, _callId);
    }

    // The echo starts once its prompt has been played (or after 15 s, if the 
    // speech never comes)
    if (_mode == Mode::ECHO && !_echoLive &&
        ((_echoPromptDone && _playQueue.empty()) || 
         _clock->timeMs() > _echoEnterMs + 15000)) {
        _echoLive = true;
        _log->info("Call %u/%d echoing (jitter buffer %u ms)", _lineId, _callId, 
            _jbMarginMs == 0 ? 0 : _bridge->_parrotEchoJitterMs);
    }

    if (_mode == Mode::TONE) {
        _toneAudioRateTick(tickMs);
    } else if (_mode == Mode::PARROT) {
        _parrotAudioRateTick(tickMs);
    } else if (_mode == Mode::PROGRAM) {
        _programAudioRateTick(tickMs);
    }
}

// How long speech that was asked for can take to come
#define SAY_MAX_WAIT_MS (30 * 1000)

void BridgeCall::_applyNoiseCheck() {
    // (not trunks and our own internal calls: that is everybody at once)
    if (_bridge && _bridge->_noise.on && _mode == Mode::NORMAL && !_trunk && !_permanent &&
        !Bridge::inNodeList(_bridge->_noise.ignore, _remoteNodeNumber))
        _bridgeIn.setNoiseMute(_bridge->_noise.periodMs, _bridge->_noise.minDb, _bridge->_noise.clipMs);
    else
        _bridgeIn.setNoiseMute(0, 0, 0);
}

// Says what there is to say about the noise. The next piece is asked for when all of the
// one before is on the play queue, so that they stay in order with no gap.
void BridgeCall::_noiseTick() {
    if (!_noiseTelling)
        return;
    // (speech that never comes doesn't hold up the rest)
    if (_ttsOutstanding > 0 && _clock->timeMs() > _ttsAskedMs + SAY_MAX_WAIT_MS)
        _ttsOutstanding = _ttsDiscard = 0;
    while (!_noiseSteps.empty() && _ttsOutstanding == 0) {
        const string step = _noiseSteps.front();
        _noiseSteps.pop_front();
        if (!step.empty()) {
            requestTTS(step.c_str());
            continue;
        }
        // Not louder than the speech
        const std::vector<int16_t>& clip = _bridgeIn.noiseClip();
        double power = 0;
        for (int16_t s : clip)
            power += (double)s * s;
        const double rms = clip.empty() ? 0 : sqrt(power / clip.size()) / 32768.0;
        const double gain = rms > 0.05 ? 0.05 / rms : 1;
        for (size_t i = 0; i + BLOCK_SIZE_48K <= clip.size(); i += BLOCK_SIZE_48K) {
            int16_t pcm[BLOCK_SIZE_48K];
            for (unsigned k = 0; k < BLOCK_SIZE_48K; k++)
                pcm[k] = (int16_t)(clip[i + k] * gain);
            _playQueue.push(PCM16Frame(pcm, BLOCK_SIZE_48K));
        }
    }
}

void BridgeCall::_applyJitterBuffer() {
    if (_jbMarginMs != 0 && _bridge->_jbMinMs < _bridge->_jbMaxMs)
        _bridgeIn.setJitterBufferAdaptive(_bridge->_jbMinMs, _bridge->_jbMaxMs);
    else
        _bridgeIn.setJitterBufferInitialMargin(_jbMarginMs);
}

void BridgeCall::_applySquelchTrim() {
    _applyNoiseCheck();
    // (the echo sends back all of it, at once)
    if (_mode == Mode::ECHO) {
        _bridgeIn.setTrimMs(0);
        _bridgeIn.setFilter(nullptr);
        _bridgeIn.setEmphasis(EmphasisKind::NONE);
        return;
    }
    if (_bridge)
        _bridgeIn.setFilter(_bridge->_denoise && _bridge->_denoise->get(_remoteNodeNumber) ? 
            &_bridge->_denoiseFactory : nullptr);
    if (_bridge && _bridge->_emphasis)
        _bridgeIn.setEmphasis((EmphasisKind)_bridge->_emphasis->get(_remoteNodeNumber));
    if (_bridge && _bridge->_squelchTrim)
        _bridgeIn.setTrimMs(_bridge->_squelchTrim->get(_remoteNodeNumber));
}

void BridgeCall::oneSecTick() {

    // (a trim that is changed is used from the next transmission)
    _applySquelchTrim();

    // Command mode ends with the link, so that it can't start again by itself with the 
    // next one
    if (!_commandNode.empty() && !_bridge->isNodeConnected(_commandNode))
        _commandMode("");
    if (_commandToneHz && _bridge->_radioSpeech.on && _clock->isPastWindow(_lastDtmfRxMs, 1000)) {
        requestTTS(_commandSay.c_str());
        _commandToneHz = 0;
    }
    if (_commandToneHz && _clock->isPastWindow(_lastDtmfRxMs, 1000)) {
        PayloadTone payload;
        payload.freq = _commandToneHz;
        payload.level = 0.5;
        payload.durationMs = _commandToneMs;
        MessageWrapper msg(Message::Type::SIGNAL, Message::SignalType::TONE, 
            sizeof(payload), (const uint8_t*)&payload, 0, _clock->time());
        msg.setSource(_bridgeLineId, _bridgeCallId);
        msg.setDest(_lineId, _callId);
        _sink->consume(msg);
        _commandToneHz = 0;
    }

    // Has a full DMTF sequence been collected?
    if (!_dtmfAccumulator.empty() && 
         _clock->isPastWindow(_lastDtmfRxMs, DTMF_WINDOW_MS)) {
        _processDtmfCommand(_dtmfAccumulator);
        _dtmfAccumulator.clear();
    }

    // Refresh the talker as long as there is active audio being 
    // transmitted.
    if (_bridgeOut.isActiveRecently())
        _signalTalker();

    // Mode-specific activity
    if (_mode == Mode::NORMAL) 
        _normalOneSecTick();
    else if (_mode == Mode::PARROT)
        _parrotOneSecTick();
    else if (_mode == Mode::ECHO)
        _echoOneSecTick();
}

void BridgeCall::_normalOneSecTick() {
    // General timeout
    if (_callMaxDurationMs != 0 && 
        _clock->isPastWindow(_callStartMs, _callMaxDurationMs)) {
        // (a session limit, not a timeout in the stats: that is a transmission
        // that went on too long, as app_rpt's time-out timer)
        _log->info("Timing out call %u/%d", _lineId, _callId);
        _forceEnd();
    }
}

void BridgeCall::setOutputTalkerId(const char* talkerId) {
    if (_outputTalkerId != talkerId) {
        _outputTalkerId = talkerId;
    }
}

void BridgeCall::_signalTalker() {
    MessageWrapper msg(Message::Type::SIGNAL, Message::SignalType::CALL_TALKERID, 
        // Include the null termination
        _outputTalkerId.length() + 1, (const uint8_t*)_outputTalkerId.c_str(), 
        0, 0);
    msg.setSource(LINE_ID, CALL_ID);
    msg.setDest(_lineId, _callId);
    _bridgeOut.consume(msg);
}

void BridgeCall::_processTTSAudio(const Message& frame) {

    // Speech from before the parrot was left
    if (_ttsDiscard > 0) {
        if (frame.getType() == Message::Type::TTS_END) {
            _ttsDiscard--;
            if (_ttsOutstanding > 0)
                _ttsOutstanding--;
        }
        return;
    }

    // Anything that comes back from TTS goes to the play queue without
    // regard for state/mode.
    if (frame.getType() == Message::Type::TTS_AUDIO) {
        // The speech for the summary of a recording is kept until it's all there
        if (_mode == Mode::PARROT && _summaryActive &&
            _summarySpeechDone < _summarySpeech.size() && 
            frame.size() == BLOCK_SIZE_48K * sizeof(int16_t))
            _summarySpeech[_summarySpeechDone].push_back(
                PCM16Frame((const int16_t*)frame.body(), BLOCK_SIZE_48K));
        else 
            _loadAudioMessage(frame, _playQueue);
    } 
    // Special handling for the END signal
    else if (frame.getType() == Message::Type::TTS_END) {
        if (_ttsOutstanding > 0)
            _ttsOutstanding--;
        if (_mode == Mode::PARROT) 
            _processParrotTTS_END(frame);
        else if (_mode == Mode::LISTEN)
            _listenPromptDone = true;
        // (not for speech asked for before the echo, still on its way)
        else if (_mode == Mode::ECHO && _ttsOutstanding == 0)
            _echoPromptDone = true;
        else if (_mode == Mode::PROGRAM) 
            _processProgramTTS_END();
    }
}

bool BridgeCall::_isRadio() const {
    return _lineId != _bridge->_networkDestLineId && _remoteNodeNumber == "radio";
}

bool BridgeCall::_isSpeakingRadio() const {
    return _bridge && _bridge->_radioSpeech.on && _mode == Mode::NORMAL && _isRadio();
}

// The most that waits to be said (the oldest goes first), and how many of them can be
// text messages
#define MAX_SAY_WAITING (10)
// The same for news, if speech doesn't wait until nobody transmits
#define MAX_NEWS_WAITING (100)
// The next is asked for when this much is left of the one before, so that the radio 
// doesn't unkey between them (20 ms each)
#define SAY_NEXT_FRAMES (25)
#define MAX_MESSAGES_WAITING (3)
#define MESSAGE_START "Message from "

unsigned BridgeCall::_messagesWaiting() const {
    return std::count_if(_sayWaiting.begin(), _sayWaiting.end(), 
        [](const Waiting& w) { return w.text.starts_with(MESSAGE_START); });
}

void BridgeCall::sayMessage(const string& text) {
    if (!_isSpeakingRadio())
        return;
    if (_messagesWaiting() >= MAX_MESSAGES_WAITING) {
        _log->info("Too many text messages at once: this one isn't read");
        return;
    }
    _sayWaiting.push_back({ text });
}

void BridgeCall::_sayLater(const string& text, bool news) {
    if (_sayWaiting.size() >= (_bridge->_radioSpeech.hold ? MAX_SAY_WAITING : MAX_NEWS_WAITING))
        _sayWaiting.pop_front();
    _sayWaiting.push_back({ text, news });
}

void BridgeCall::sayNews(const string& text) {
    if (_isSpeakingRadio())
        _sayLater(text, true);
}

unsigned BridgeCall::dropNews() {
    return std::erase_if(_sayWaiting, [](const Waiting& w) { return w.news; });
}

void BridgeCall::_sayTick() {
    if (_sayWaiting.empty())
        return;
    if (!_isSpeakingRadio()) {
        _sayWaiting.clear();
        return;
    }
    // (speech that never came doesn't hold up the rest)
    if (_ttsOutstanding > 0 && _clock->timeMs() > _ttsAskedMs + SAY_MAX_WAIT_MS)
        _ttsOutstanding = _ttsDiscard = 0;
    // One at a time, so that the ones after it wait again if someone transmits
    if (_ttsOutstanding > 0 || _playQueue.size() > (_bridge->_radioSpeech.hold ? 0 : SAY_NEXT_FRAMES) || 
        _bridge->_speechMustWait())
        return;
    const string text = _sayWaiting.front().text;
    _sayWaiting.pop_front();
    _requestTTS(Message::Type::TTS_REQ, text.c_str(), 0, 0);
}

// How long speech stays ducked after someone stops talking, and how many frames it 
// takes to come back up
#define SPEECH_DUCK_HOLD_MS (500)
#define SPEECH_DUCK_RELEASE_FRAMES (15)

/** 
 * Speech over the conference, which stays as loud as it is.
 * @param speech Gets the result
 */
void BridgeCall::_mixSpeech(int16_t* speech, const int16_t* conference, bool talking, uint64_t nowMs) {
    if (talking)
        _conferenceMs = nowMs;
    const float ducked = powf(10.0f, -_bridge->_radioSpeech.duckDb / 20.0f);
    const bool duck = _conferenceMs != 0 && nowMs < _conferenceMs + SPEECH_DUCK_HOLD_MS;
    const float from = _speechGain;
    // (down within a frame, up slowly)
    const float to = duck ? ducked : std::min(1.0f, from + (1.0f - ducked) / SPEECH_DUCK_RELEASE_FRAMES);
    for (unsigned i = 0; i < BLOCK_SIZE_48K; i++) {
        const float gain = from + (to - from) * i / BLOCK_SIZE_48K;
        const long v = lroundf(speech[i] * gain) + (talking ? conference[i] : 0);
        speech[i] = (int16_t)std::clamp(v, -32768L, 32767L);
    }
    _speechGain = to;
}

/** @param node Empty: the end of it */
void BridgeCall::_commandMode(const string& node) {
    if (node.empty()) {
        _log->info("Command mode off (%s)", _commandNode.c_str());
        _commandToneHz = 450;
        _commandSay = "Command mode off.";
    }
    else {
        _log->info("Command mode: DTMF goes to %s until #", node.c_str());
        _bridge->_lastLinkNode = node;
        // (as app_rpt's)
        _commandToneHz = 900;
        _commandSay = "Command mode, " + _bridge->sayNode(node, "node ") + ".";
    }
    _commandToneMs = 200;
    _commandNode = node;
}

/** 
 * The permanent links by DTMF.
 * @param f 1: not permanent any more (and disconnected), 2: monitor, 3: transceive 
 */
void BridgeCall::_permanentLinkCommand(unsigned f, const string& node) {
    // These outlast the call and a restart, so they aren't for everyone who is connected: 
    // only for the node's own radio, and the nodes that were given the link functions
    if (!_isRadio() && (_bridge->_dtmfLinkNodes.empty() || !_bridge->_dtmfLinkAllowed(*this))) {
        _log->info("DTMF permanent link function *81%u%s from %s ignored (only from the radio, or AMP_DTMF_LINK_NODES)", 
            f, node.c_str(), _remoteNodeNumber.c_str());
        requestTTS("Not allowed.");
        return;
    }
    _countCommand("*81" + std::to_string(f) + node);
    const bool before = _bridge->_isPermanentLink(node);
    const string r = _bridge->ilink(10 + f, node);
    _log->info("DTMF *81%u%s: %s", f, node.c_str(), r.c_str());
    const string name = _bridge->sayNode(node, "node ");
    string say;
    if (f == 1)
        say = before ? "Permanent link to " + name + " removed." : "No permanent link to " + name + ".";
    else if (r.find(" is a permanent ") != string::npos)
        say = string(f == 2 ? "Permanent monitor link to " : "Permanent link to ") + name + ".";
    else
        say = "Unable to make a permanent link to " + name + ".";
    requestTTS(say.c_str());
}

void BridgeCall::_processDtmfCommand(const string& cmd) {

    // The digits below are looked at from the second one on
    if (cmd[0] != '*') {
        _log->info("DTMF %s ignored (commands start with *)", cmd.c_str());
        return;
    }

    // As in AllStarLink's own setup: *806 is *71
    if (cmd == "*806") {
        _processDtmfCommand("*71");
        return;
    }

    if (_isRadio()) {
        // (a node that is connected got its command mode when it was dialed)
        if (cmd.starts_with("*4")) {
            _log->info("DTMF %s: no such node is connected", cmd.c_str());
            _commandToneHz = 250;
            _commandSay = "Not connected.";
            _commandToneMs = 600;
            return;
        }
        // 0 is the last node, as in app_rpt
        if (cmd == "*10" || cmd == "*20" || cmd == "*30")
            if (const string node = _bridge->lastLinkNode(); !node.empty()) {
                _processDtmfCommand(cmd.substr(0, 2) + node);
                return;
            }
        if (cmd == "*8110" || cmd == "*8120" || cmd == "*8130")
            if (const string node = _bridge->lastLinkNode(); !node.empty()) {
                _processDtmfCommand(cmd.substr(0, 4) + node);
                return;
            }
    }

    // *811, *812 and *813: ilink 11, 12 and 13
    if (Bridge::isPermanentFunction(cmd)) {
        _permanentLinkCommand(cmd[3] - '0', cmd.substr(4));
        return;
    }

    // Anything that isn't unrecognized counts as a command that was run
    if ((cmd.starts_with("*3") && cmd.length() > 2) || cmd.starts_with("*71") || 
        cmd.starts_with("*70") || cmd == "*76")
        _countCommand(cmd);

    // *77 archive on, *78 archive off: only for the nodes in the DTMF link list,
    // and nothing at all if the node has no archive set up for it
    if (cmd == "*77" || cmd == "*78") {
        if (!_bridge->_dtmfArchive || _bridge->_dtmfLinkNodes.empty()) {
            _log->info("DTMF %s from %s ignored (%s)", cmd.c_str(), _remoteNodeNumber.c_str(),
                !_bridge->_dtmfArchive ? "no AMP_ARCHIVE=ON or OFF for this node" : "no AMP_DTMF_LINK_NODES");
            return;
        }
        if (!_bridge->_dtmfLinkAllowed(*this)) {
            _log->info("DTMF %s from %s ignored (not in AMP_DTMF_LINK_NODES)", 
                cmd.c_str(), _remoteNodeNumber.c_str());
            requestTTS("Not allowed.");
            return;
        }
        _countCommand(cmd);
        const string say = _bridge->_dtmfArchive(cmd == "*77");
        _log->info("DTMF %s from %s: %s", cmd.c_str(), _remoteNodeNumber.c_str(), say.c_str());
        if (!say.empty())
            requestTTS(say.c_str());
        return;
    }

    // *1xxxx disconnect, *2xxxx monitor, *3xxxx connect to node (transceive)
    const bool linkFunction = cmd.length() > 2 && (cmd[1] == '1' || cmd[1] == '2' || cmd[1] == '3') &&
        cmd.find_first_not_of("0123456789", 2) == string::npos;
    if ((linkFunction || cmd.starts_with("*71")) && !_bridge->_dtmfLinkAllowed(*this)) {
        _log->info("DTMF link function %s from %s ignored (not in AMP_DTMF_LINK_NODES)", 
            cmd.c_str(), _remoteNodeNumber.c_str());
        requestTTS("Not allowed.");
        return;
    }
    if (linkFunction && (cmd[1] == '1' || cmd[1] == '2')) {
        _countCommand(cmd);
        const string r = _bridge->ilink(cmd[1] - '0', cmd.substr(2));
        _log->info("DTMF %s: %s", cmd.c_str(), r.c_str());
    }
    else if (cmd.starts_with("*3")) {
        // Parse off the node number
        string targetNode = cmd.substr(2);
        if (!targetNode.empty()) {

            _log->info("DTMF request to call %s -> %s", 
                _bridge->_nodeNumber.c_str(), targetNode.c_str());

            // The Bridge keeps track of the link (it shows as connecting)
            _bridge->ilink(3, targetNode);

            // Enqueue a simple TTS prompt request
            {
                PayloadTTS payload = { 0 };
                MessageWrapper msg(Message::Type::TTS_REQ, 0, 
                    sizeof(payload), (const uint8_t*)&payload, 0, 0);
                msg.setSource(_bridgeLineId, _sessionCallId);
                msg.setDest(_bridge->_simpleTtsLineId, Message::UNKNOWN_CALL_ID);
                _bridge->_bus.consume(msg);
            }
        }
    }
    // *0N moves this call to channel N (1 and up) and *00 back to the main channel
    else if (cmd.starts_with("*0") && cmd.length() > 2 && 
        cmd.find_first_not_of("0123456789", 2) == string::npos) {
        // (a long run of digits isn't a channel)
        const unsigned channel = cmd.length() > 5 ? 99999 : (unsigned)atoi(cmd.c_str() + 2);
        _countCommand(cmd);
        _log->info("DTMF request for channel %u", channel);
        _bridge->_moveToChannel(*this, channel);
    }
    // *71 drop all outbound calls
    else if (cmd.starts_with("*71")) {

        _log->info("DTMF request to disconnect all");

        // Everything but the permanent links (app_rpt's ilink 6)
        _bridge->ilink(6, "");
    }
    // *70 status
    else if (cmd.starts_with("*70")) {

        _log->info("DTMF request for status");

        // Get a list of the nodes connected
        vector<string> nodes = _bridge->getConnectedNodes();
        string prompt;
        char p1[32];
        if (nodes.size() == 1)
            snprintf(p1, sizeof(p1), "One connection. ");
        else 
            snprintf(p1, sizeof(p1), "%d connections. ", (int)nodes.size());
        prompt += p1;
        unsigned count = 0;
        for (auto n : nodes) {
            if (count > 0)
                prompt += " and ";
            // Enforce a limit to prevent an overly long prompt
            if (count > MAX_TELEMETRY_NODE_COUNT) {
                prompt += "several others";
                break;
            }
            prompt += _bridge->sayNode(n, "");
            count++;
        }
        prompt += ".";
        requestTTS(prompt.c_str());
    }
    else if (cmd == "*76") {
        
        _log->info("DTMF request for parrot");

        _parrotByCommand = true;
        _parrotSavedMaxMs = _callMaxDurationMs;
        _parrotKeys.clear();
        _enterParrotMode();
    }
    else {
        _log->info("Unrecognized DTMF command ignored %s", cmd.c_str());
    }
}

// ===== Conference Mode Related ===============================================

void BridgeCall::_processNormalAudio(const Message& msg) {   
    assert(msg.getType() == Message::Type::AUDIO);
    assert(msg.size() == BLOCK_SIZE_48K * 2);
    assert(msg.getFormat() == CODECType::IAX2_CODEC_SLIN_48K);
    const uint8_t* p = msg.body();
    _stageInSilent = true;
    for (unsigned i = 0; i < BLOCK_SIZE_48K; i++, p += 2) {
        _stageIn[i] = unpack_int16_le(p);
        if (_stageIn[i] != 0)
            _stageInSilent = false;
    }
    _stageInSet = true;
}

/**
 * The Bridge calls this function to collect this call's contribution to the 
 * conference audio. 
 */
void BridgeCall::extractInputAudio(int16_t* pcmBlock, unsigned blockSize, 
    int calls, uint32_t tickMs, int16_t scale_q11) {
    assert(blockSize == BLOCK_SIZE_48K);   
    if (_stageInSet) {
        // Make the fixed-point scale factor
        const int16_t scaleFixed = 0x7fff / (int16_t)calls;
        // Vector multiply accumulate
        // #### TODO: HW ACCELERATOR
        for (unsigned i = 0; i < blockSize; i++) {
            // Fixed-point multiply and accumulate is spelled out here
            // to give the compiler the best chance at optimization.
            int32_t product = (int32_t)scaleFixed * (int32_t)_stageIn[i];
            product >>= 15;            
            // Now multiply the q15 audio value by the q11 scaling factor
            product *= (int32_t)scale_q11;
            product >>= 11;
            // Contribute to the existing audio value
            pcmBlock[i] += product;
        }
    }
}

void BridgeCall::clearInputAudio() {
    _stageInSet = false;
    _lastOutputSet = false;
    _parrotLiveInSet = false;
}

/**
 * The bridge calls this function to set the final output audio for this call.
 * Takes 48K PCM and passes it into the BridgeOut pipeline for transcoding, etc.
 */
// Speech comes in pieces: a message isn't over while more of it is on its way, but 
// no longer than this after the last piece
#define MESSAGE_GAP_MS (2000)
// A greeting that hasn't started this long after it was due: the caller is let in
// without it. The first is when nothing has been asked for, the second when the 
// speech doesn't come.
#define GREETING_NONE_MS (500)
#define GREETING_MAX_WAIT_MS (10 * 1000)

// Still waiting for a greeting?
bool BridgeCall::_holdConference(uint64_t now) const {
    if (_holdDueMs == 0)
        return false;
    if (_inMessage || now < _holdDueMs + GREETING_NONE_MS)
        return true;
    return (_ttsOutstanding > 0 || _scheduledAudio) && now < _holdDueMs + GREETING_MAX_WAIT_MS;
}

void BridgeCall::_playEndTick(bool output, bool voice) {
    if (output) {
        _outputVoice = voice;
        _awaitUnkey = false;
        return;
    }
    const bool ended = _lastCycleGeneratedOutput;
    if (!ended && !_awaitUnkey)
        return;
    const bool unkeyed = _outputVoice && !_talkers.empty() && std::all_of(_talkers.begin(), _talkers.end(),
        [](const BridgeCall* c) { return c->isActive() && c->isUnkeyed(); });
    if (!ended && !unkeyed)
        return;
    _awaitUnkey = _outputVoice && !unkeyed;
    PayloadPlayEnd payload = { .voice = _outputVoice, .unkeyed = unkeyed };
    MessageWrapper msg(Message::Type::SIGNAL, Message::SignalType::PLAY_END, 
        sizeof(payload), (const uint8_t*)&payload, 0, _clock->time());
    msg.setSource(_bridgeLineId, _bridgeCallId);
    msg.setDest(_lineId, _callId);
    _sink->consume(msg);
}

void BridgeCall::setConferenceOutput(const int16_t* pcm48k, unsigned blockSize, uint32_t tickMs,
    unsigned mixCount) {

    assert(blockSize == BLOCK_SIZE_48K);

    // IMPORTANT: The final output for a call is the combination
    // of any synthetic material on the play queue and whether 
    // is coming it from the conference.
    //
    // This should be the ONLY place in this class where a frame
    // of audio is passed to the _bridgeOut.
    // 
    // This is also the place where an UNKEY event is requested on
    // the trailing edge of contributed audio.

    int16_t outputPCM48[BLOCK_SIZE_48K] = { 0 };
    int16_t sources = 0;

    // A message to this caller is heard by itself: the conference is left out until
    // it's over, and while a greeting is waited for. Not on this node's own radio, 
    // where the conference goes on under the speech.
    const bool over = _isSpeakingRadio();
    // (someone started to transmit after the speech was asked for)
    const bool wait = over && !_inMessage && _bridge->_speechMustWait();
    const uint64_t nowMs = _clock->timeMs();
    if (_playQueue.empty())
        _overFrames = 0;
    // (the parrot and the others time what they play themselves)
    if (_mode != Mode::NORMAL) {
        _inMessage = false;
        _holdDueMs = 0;
    }
    else if (_overFrames > 0)
        _overFrames--;
    else if (wait) {
    }
    else if (!_playQueue.empty()) {
        _inMessage = true;
        _messageLastMs = nowMs;
        if (!over)
            mixCount = 0;
    }
    else if (_inMessage) {
        if (_ttsOutstanding > 0 && nowMs <= _messageLastMs + MESSAGE_GAP_MS) {
            // The next piece isn't here yet: silence, so that it stays keyed
            sources++;
            if (!over)
                mixCount = 0;
        } else {
            _inMessage = false;
            // (that was the greeting, if it was due)
            if (nowMs >= _holdDueMs && _ttsOutstanding == 0 && !_scheduledAudio)
                _holdDueMs = 0;
        }
    }
    if (_holdConference(nowMs))
        mixCount = 0;
    else
        _holdDueMs = 0;

    // If there is anything in the play queue then contribute it to 
    // the final output.
    if (!_playQueue.empty() && !wait) {
        sources++;
        assert(_playQueue.front().size() == BLOCK_SIZE_48K);
        memcpy(outputPCM48, _playQueue.front().data(), BLOCK_SIZE_48K * sizeof(int16_t));
        _playQueue.pop();
    }

    // A call muted for an RX timeout hears nothing from the conference (only
    // what is played to it, ex: the timeout message)
    // (nor does one that is being told that it sends noise, before it is dropped)
    if (_rxMuted || _noiseDropping)
        mixCount = 0;

    // The audio processing of the radio: only what comes from the others
    int16_t processed[BLOCK_SIZE_48K];
    if (mixCount > 0 && _mode == Mode::NORMAL && _bridge && _bridge->_radioAudio && 
        _bridge->_radioAudio->isTxOn() && _isRadio()) {
        uint64_t& lastMs = _bridge->_radioAudioMs;
        if (lastMs == 0 || nowMs > lastMs + 3 * BLOCK_PERIOD_MS)
            _bridge->_radioAudio->txStart(lastMs == 0 ? 60000 : (uint32_t)std::min<uint64_t>(nowMs - lastMs, 60000));
        lastMs = nowMs;
        memcpy(processed, pcm48k, sizeof(processed));
        _bridge->_radioAudio->txProcess(processed, BLOCK_SIZE_48K);
        pcm48k = processed;
    }

    // If we are in conference mode then mix in the conference output
    if (over) {
        if (mixCount > 0)
            sources++;
        _mixSpeech(outputPCM48, pcm48k, mixCount > 0, nowMs);
    }
    else if ((_mode == Mode::NORMAL || _mode == Mode::LISTEN) && mixCount > 0) {
        sources++;
        if (sources == 1) {
            for (unsigned i = 0; i < BLOCK_SIZE_48K; i++) 
                outputPCM48[i] = pcm48k[i];
        } else {
            for (unsigned i = 0; i < BLOCK_SIZE_48K; i++) 
                // Sources are scaled individually first to avoid overflow
                outputPCM48[i] = (outputPCM48[i] >> 1) + (pcm48k[i] >> 1);
        }
    }

    // GSM goes 4 frames (80 ms) to a packet (EchoLink): a transmission
    // goes on with silence to the end of its last packet, from this call's own
    // encoder. (Silence from anywhere else would leave the far end's decoder out
    // of step with the encoder, and a steady tone after that comes out quiet.)
    if (sources == 0 && _lastCycleGeneratedOutput && (_outFramesInSpurt % 4) != 0 &&
        _bridgeIn.getCodec() == CODECType::IAX2_CODEC_GSM_FULL)
        sources = 1;

    if (_bridge && _isRadio())
        _playEndTick(sources > 0, _mode == Mode::NORMAL && _talking && mixCount > 0);

    // If there was any audio contributed then make a message and send it
    if (sources > 0) {
        // #### TODO: DO TIMES MATTER HERE?
        MessageWrapper msg(Message::Type::AUDIO, CODECType::IAX2_CODEC_PCM_48K, 
            BLOCK_SIZE_48K * 2, (const uint8_t*)outputPCM48, 0, tickMs);
        msg.setSource(LINE_ID, CALL_ID);
        msg.setDest(_lineId, _callId);
        _bridgeOut.consume(msg);

        // Keep a copy for the listen channel
        memcpy(_lastOutput, outputPCM48, sizeof(_lastOutput));
        _lastOutputSet = true;

        _lastCycleGeneratedOutput = true;
        _outFramesInSpurt++;
    }
    // If there was no audio contributed then consider a UNKEY event on the
    // trailing edge.
    else {
        if (_lastCycleGeneratedOutput) {
            MessageEmpty msg = MessageEmpty::signal(Message::SignalType::RADIO_UNKEY_GEN); 
            msg.setSource(LINE_ID, CALL_ID);
            msg.setDest(_lineId, _callId);
            _bridgeOut.consume(msg);
        }
        _lastCycleGeneratedOutput = false;
        _outFramesInSpurt = 0;
    }
}

// ===== Tone Mode Related ====================================================

void BridgeCall::_toneAudioRateTick(uint32_t tickMs) {
    if (_toneActive) {
        // Make a tone at 48K
        int16_t data[BLOCK_SIZE_48K];
        for (unsigned i = 0; i < BLOCK_SIZE_48K; i++) {
            data[i] = (_toneLevel * cos(_tonePhi)) * 32767.0f;
            _tonePhi += _toneOmega;
        }
        _tonePhi = fmod(_tonePhi, 2.0f * 3.14159f);
        // Queue a tick's worth of output
        _playQueue.push(PCM16Frame(data, BLOCK_SIZE_48K));
    }
}

// ===== Parrot Related =======================================================

void BridgeCall::_enterParrotMode() {
    _mode = Mode::PARROT;
    _parrotState = ParrotState::CONNECTED;
}

/** 
 * A digit in the parrot that somebody went to with *76. 
 * @returns True if it was part of leaving it (# or *76), and isn't one of the parrot's
 */
bool BridgeCall::_parrotExitKey(char symbol) {
    if (_mode != Mode::PARROT && _mode != Mode::LISTEN && _mode != Mode::ECHO)
        return false;
    const uint64_t now = _clock->timeMs();
    if (now > _parrotKeysMs + DTMF_WINDOW_MS)
        _parrotKeys.clear();
    _parrotKeysMs = now;
    if (symbol == '#') {
        _leaveParrotMode();
        return true;
    }
    _parrotKeys = symbol == '*' ? string("*") : _parrotKeys + symbol;
    if (_parrotKeys == "*76") {
        _leaveParrotMode();
        return true;
    }
    if (_parrotKeys == "*" || _parrotKeys == "*7")
        return true;
    _parrotKeys.clear();
    return false;
}

void BridgeCall::_leaveParrotMode() {
    _log->info("Call %u/%d leaving the parrot", _lineId, _callId);
    if (_mode == Mode::ECHO)
        _endEcho();
    _listenJoined = false;
    _parrotByCommand = false;
    _parrotKeys.clear();
    // Whatever it was doing
    _parrotState = ParrotState::NONE;
    _stopSummary();
    _calTone = _calToneStopping = false;
    _scheduledAudio = nullptr;
    _captureQueue = std::queue<PCM16Frame>();
    _captureQueueDepth = 0;
    _playQueue = std::queue<PCM16Frame>();
    _ttsDiscard = _ttsOutstanding;
    setOutputTalkerId("");
    _callMaxDurationMs = _parrotSavedMaxMs;
    _enterNormalMode();
    _countCommand("*76");
    // (the radio's own has a tone if there is no speech)
    if (_isRadio()) {
        _lastDtmfRxMs = _clock->timeMs();
        _commandToneHz = 450;
        _commandToneMs = 200;
        _commandSay = "Parrot off.";
    } else
        requestTTS("Parrot off.");
}

// ===== Parrot Listen Channel ================================================

void BridgeCall::_enterListenMode() {
    _mode = Mode::LISTEN;
    // Joined when the prompt is over (right away if there isn't one)
    _listenJoined = _bridge->_parrotListenPrompt.empty();
    _listenPromptDone = false;
    _listenEnterMs = _clock->timeMs();
    // No session limit on the listen channel
    _callMaxDurationMs = 0;
    // Drop any parrot activity in progress
    _parrotState = ParrotState::NONE;
    _stopSummary();
    _captureQueue = std::queue<PCM16Frame>();
    _captureQueueDepth = 0;
    _playQueue = std::queue<PCM16Frame>();
    if (!_bridge->_parrotListenPrompt.empty())
        requestTTS(_bridge->_parrotListenPrompt.c_str());
}

bool BridgeCall::isParrotGreetingOrGoodbye() const {
    if (_mode != Mode::PARROT)
        return false;
    switch (_parrotState) {
        case ParrotState::CONNECTED:
        case ParrotState::WAITING_FOR_NET_TEST:
        case ParrotState::GREETING_0:
        case ParrotState::TTS_GREETING_0:
        case ParrotState::PLAYING_GREETING_0:
        case ParrotState::GREETING_1:
        case ParrotState::TTS_GREETING_1:
        case ParrotState::PLAYING_GREETING_1:
        case ParrotState::TTS_GOODBYE:
        case ParrotState::PLAYING_GOODBYE:
            return true;
        default:
            return false;
    }
}

void BridgeCall::_leaveListenMode() {
    _mode = Mode::PARROT;
    _listenJoined = false;
    _playQueue = std::queue<PCM16Frame>();
    _captureQueue = std::queue<PCM16Frame>();
    _captureQueueDepth = 0;
    // The session limit starts again
    _callStartMs = _clock->timeMs();
    _callMaxDurationMs = _permanent ? 0 : _bridge->_parrotSessionLimitMs;
    // No greeting or network test again: the prompt (if any), then waiting
    // for the caller to talk. The parrot.back block, unless 
    // AMP_PARROT_LISTEN_EXIT_PROMPT says otherwise.
    bool saying;
    if (_bridge->_parrotListenExitPromptSet) {
        saying = !_bridge->_parrotListenExitPrompt.empty();
        if (saying)
            requestTTS(_bridge->_parrotListenExitPrompt.c_str());
    } else
        saying = _sayParrotBlock("parrot.back");
    _parrotState = saying ? ParrotState::TTS_GREETING_1 : ParrotState::WAITING_FOR_RECORD;
    _parrotStateStartMs = _clock->time();
}

// ===== Parrot Real Time Echo ================================================
//
// DTMF 6: what the caller sends comes straight back, with no recording and no
// analysis. The audio goes through a jitter buffer of its own (the parrot's
// is 200 ms) and is sent back in the same 20 ms tick that it comes out of it.

void BridgeCall::_enterEchoMode() {
    _mode = Mode::ECHO;
    _echoLive = false;
    _echoPromptDone = false;
    _echoEnterMs = _clock->timeMs();
    // Drop any parrot activity in progress
    _parrotState = ParrotState::NONE;
    _stopSummary();
    _calTone = _calToneStopping = false;
    _scheduledAudio = nullptr;
    _captureQueue = std::queue<PCM16Frame>();
    _captureQueueDepth = 0;
    _playQueue = std::queue<PCM16Frame>();
    // No squelch trim (it holds the audio back), and a short jitter buffer
    // (from the next transmission). A call that bypasses the jitter buffer 
    // still does.
    _bridgeIn.setTrimMs(0);
    _bridgeIn.setFilter(nullptr);
    _bridgeIn.setEmphasis(EmphasisKind::NONE);
    _bridgeIn.setJitterBufferInitialMargin(_jbMarginMs == 0 ? 0 : _bridge->_parrotEchoJitterMs);
    if (!_sayParrotBlock("echo"))
        _echoPromptDone = true;
}

void BridgeCall::_endEcho() {
    _mode = Mode::PARROT;
    _echoLive = false;
    _playQueue = std::queue<PCM16Frame>();
    _applyJitterBuffer();
    _applySquelchTrim();
}

void BridgeCall::_leaveEchoMode() {
    _endEcho();
    // The session limit goes on from where it was: the prompt (if any), then
    // waiting for the caller to talk
    _parrotState = _sayParrotBlock("parrot.back") ? 
        ParrotState::TTS_GREETING_1 : ParrotState::WAITING_FOR_RECORD;
    _parrotStateStartMs = _clock->time();
}

void BridgeCall::_processEchoAudio(const Message& msg) {
    // Nothing until the prompt is over
    if (!_echoLive)
        return;
    int16_t pcm48k[BLOCK_SIZE_48K];
    const uint8_t* p = msg.body();
    for (unsigned i = 0; i < BLOCK_SIZE_48K; i++, p += 2)
        pcm48k[i] = unpack_int16_le(p);
    // Played this tick (one frame comes out of the jitter buffer each tick, 
    // so this is never more than one deep, unless speech is still coming in:
    // never let it fall behind)
    while (_playQueue.size() >= 3)
        _playQueue.pop();
    _playQueue.push(PCM16Frame(pcm48k, BLOCK_SIZE_48K));
}

void BridgeCall::_echoOneSecTick() {
    // The parrot's session limit: back to the parrot, which says goodbye
    if (_callMaxDurationMs != 0 &&
        _clock->isPastWindow(_callStartMs, _callMaxDurationMs)) {
        _log->info("Call %u/%d session limit in the real time echo", _lineId, _callId);
        _endEcho();
        _parrotState = ParrotState::WAITING_FOR_RECORD;
        _parrotStateStartMs = _clock->time();
    }
}

bool BridgeCall::_sayParrotBlock(const char* block) {
    _bridge->_reloadParrotSummary();
    string lang, tag;
    ParrotSummary& summary = _speechSummary(lang, tag);
    const ParrotSummary::Values v = _greetingValues();
    const string prompt = summary.say(block, v);
    if (prompt.empty())
        return false;
    _requestSpeech(prompt, lang, tag, &summary == &_bridge->_parrotSummary ? "" :
        _bridge->_parrotSummary.say(block, v));
    return true;
}

ParrotSummary::Values BridgeCall::_greetingValues() const {
    ParrotSummary::Values v;
    v.node = _remoteNodeNumber;
    // Which of the greeting.* blocks {greeting.status} says
    if (_appClient)
        v.status = _sourceAddrValidated ? "greeting.appAuthenticated" : "greeting.appNotAuthenticated";
    else if (!_sourceAddrValidated) {
        // (not in a node's own parrot, *76: that isn't there to test the caller's 
        // registration, and a radio has none)
        if (!_parrotByCommand)
            v.status = "greeting.unregistered";
    }
    else if (_netTestResult.code == 0) {
        v.status = "greeting.ping";
        v.pingMs = _netTestResult.pokeTimeMs;
    }
    else if (Poker::Result::isUnreachable(_netTestResult.code))
        v.status = "greeting.unreachable";
    // The test was asked for and couldn't be done (DNS, the socket, or no
    // answer from the test in time): the caller still hears that
    else if (_netTestResult.code != NET_TEST_NOT_DONE)
        v.status = "greeting.testFailed";
    switch (_bridgeIn.getCodec()) {
        // (said with the summary's value.codec.* blocks: "16K linear"...)
        case CODECType::IAX2_CODEC_G711_ULAW: v.codec = "ulaw"; break;
        case CODECType::IAX2_CODEC_SLIN_16K: v.codec = "slin16"; break;
        case CODECType::IAX2_CODEC_SLIN_8K: v.codec = "slin8"; break;
        case CODECType::IAX2_CODEC_G726_AAL2: v.codec = "g726"; break;
        case CODECType::IAX2_CODEC_GSM_FULL: v.codec = "gsm"; break;
        case CODECType::IAX2_CODEC_G722: v.codec = "g722"; break;
        case CODECType::IAX2_CODEC_OPUS: v.codec = "opus"; break;
        case CODECType::IAX2_CODEC_SLIN_48K: v.codec = "slin48"; break;
        default: break;
    }
    // (on this node's own radio there is none to speak of)
    if (_isRadio())
        v.codec.clear();
    // What the node runs, when it is registered and reporting to the stats 
    // server (the test asked for it: see _parrotAudioRateTick). Not known: 
    // a phrase with {app} says nothing.
    if (!_appClient && _sourceAddrValidated && _netTestResult.appVersion[0] != 0) {
        v.appVersion.assign(_netTestResult.appVersion, 
            strnlen(_netTestResult.appVersion, sizeof(_netTestResult.appVersion)));
        v.app = _bridge->_parrotSummary.appName(v.appVersion);
    }
    return v;
}

void BridgeCall::_sayVersion() {
    const ParrotSummary::Values v = _greetingValues();
    _log->info("Version asked for (DTMF 5): %s", 
        v.appVersion.empty() ? "not known" : v.appVersion.c_str());
    const char* block = v.appVersion.empty() ? "version.unknown" : "version";
    _bridge->_reloadParrotSummary();
    string lang, tag;
    ParrotSummary& summary = _speechSummary(lang, tag);
    const string prompt = summary.say(block, v);
    // Whatever was going on stops (as for the other tests)
    _stopSummary();
    _playQueue = std::queue<PCM16Frame>();
    if (prompt.empty()) {
        _parrotState = ParrotState::WAITING_FOR_RECORD;
    } else {
        _requestSpeech(prompt, lang, tag, &summary == &_bridge->_parrotSummary ? "" :
            _bridge->_parrotSummary.say(block, v));
        // Said like the end of the greeting: then waiting for the caller
        _parrotState = ParrotState::TTS_GREETING_1;
    }
    _parrotStateStartMs = _clock->time();
}

void BridgeCall::_processListenAudio(const Message& msg) {
    // Same as conference mode: stage it for the Bridge to mix
    _processNormalAudio(msg);
}

/**
 * This function will be called by the input adaptor after the PLC and 
 * transcoding has happened.
 */
void BridgeCall::_processParrotAudio(const Message& msg) { 

    float rms = 0;
    
    // At this point all interpolation is finished and the audio is in
    // the common bus format.
    assert(msg.getType() == Message::AUDIO);
    assert(msg.size() == BLOCK_SIZE_48K * 2);
    assert(msg.getFormat() == CODECType::IAX2_CODEC_SLIN_48K);

    // Convert back to native PCM16
    int16_t pcm48k[BLOCK_SIZE_48K];
    Transcoder_SLIN_48K transcoder;
    transcoder.decode(msg.body(), BLOCK_SIZE_48K * 2, pcm48k, BLOCK_SIZE_48K);                

    // Keep a copy of the live audio for the listen channel
    memcpy(_parrotLiveIn, pcm48k, sizeof(_parrotLiveIn));
    _parrotLiveInSet = true;

    // Compute the power in the frame
    float pcm48k_2[BLOCK_SIZE_48K];
    for (unsigned i = 0; i < BLOCK_SIZE_48K; i++)
        pcm48k_2[i] = pcm48k[i] / 32767.0;
    arm_rms_f32(pcm48k_2, BLOCK_SIZE_48K, &rms);

    bool vad = rms > 0.005;

    if (vad) {
        _lastAudioRxMs = _clock->time();
        _txLastVadMs = _clock->timeMs();
        if (_tx)
            _txHadVad = true;
    }

    // (a recording starts and ends with the transmission: see _txTick)
    if (_parrotState == ParrotState::RECORDING || 
        (_parrotState == ParrotState::PAUSE_AFTER_RECORD && _recordDraining)) {
        // Where the sound starts: the playback starts there
        if (vad && _captureFirstVad < 0 && _captureQueueDepth < 1500)
            _captureFirstVad = (int)_captureQueueDepth;
        // Limit the amount of sound that can be captured
        if (_captureQueueDepth < 1500) {
            _captureQueue.push(PCM16Frame(pcm48k, BLOCK_SIZE_48K));
            _captureQueueDepth++;
        }
        if (_echo)
            _playQueue.push(PCM16Frame(pcm48k, BLOCK_SIZE_48K));
    } 
}

void BridgeCall::_parrotAudioRateTick(uint32_t tickMs) {

    if (_parrotState == ParrotState::CONNECTED) {

        setOutputTalkerId(PARROT_TALKER_ID);

        // Which language the caller is spoken to in (their call sign's country)
        if (_bridge->_callerLanguages) {
            const CallerLanguages::Result r = _bridge->_callerLanguages->find(_remoteNodeNumber);
            _language = r.spoken;
            _languageTag = r.spokenTag;
            // (in two lines: a log line is at most 127 characters)
            CallerLanguages::Result who = r;
            who.fallback.clear();
            who.spokenTag = who.tag;
            _log->info("Caller language: %s", 
                CallerLanguages::describe(_remoteNodeNumber, who).c_str());
            if (!r.fallback.empty())
                _log->info("Caller language: %s gets en (%s)", _remoteNodeNumber.c_str(), 
                    r.fallback.c_str());
            else if (r.spokenTag != r.tag)
                _log->info("Caller language: %s gets it without the tag", _remoteNodeNumber.c_str());
            // What the parrot says has to be translated into it
            if (_language != "en" && _bridge->_parrotSummaryFor(_language) == nullptr) {
                _log->info("Caller language: no %s summary, so English", _language.c_str());
                _language = "en";
                _languageTag.clear();
            }
        }

        // (nothing from an earlier call)
        _netTestResult = Poker::Result();

        if (_parrotByCommand) {
            // The caller was here already: nothing to wait for or to test, so straight
            // to the "greeting" block (ex: "Ready to record.")
            _netTestResult.code = NET_TEST_NOT_DONE;
            _parrotState = ParrotState::GREETING_1;
            _parrotStateStartMs = _clock->time();
        }
        else if (!_netTestBindAddr.empty() && !_appClient) {
            // Launch the network test for this new connection
            Poker::Request req;
            strcpyLimited(req.bindAddr, _netTestBindAddr.c_str(), sizeof(req.bindAddr));
            strcpyLimited(req.nodeNumber, _remoteNodeNumber.c_str(), sizeof(req.nodeNumber));
            req.timeoutMs = 250;
            // And what software the node runs (its stats), if the node is 
            // registered: a caller that isn't could be anyone. Never for an
            // app user: an app has no stats.
            if (_sourceAddrValidated && !_appClient)
                strcpyLimited(req.statsApiUrl, _bridge->_parrotStatsApiUrl.c_str(), 
                    sizeof(req.statsApiUrl));

            MessageWrapper msg(Message::Type::NET_DIAG_1_REQ, 0, 
                sizeof(req), (const uint8_t*)&req, 0, 0);
            msg.setSource(_bridgeLineId, _sessionCallId);
            msg.setDest(_netTestLineId, Message::BROADCAST);
            _sink->consume(msg);     

            _netTestResult.code = NET_TEST_NOT_DONE;
            _parrotState = ParrotState::WAITING_FOR_NET_TEST;
            _parrotStateStartMs = _clock->time();
        }
        else {
            _parrotState = ParrotState::GREETING_0;
            // Set a code that will bypass this part of the greeting
            _netTestResult.code = NET_TEST_NOT_DONE;
        }
    }
    else if (_parrotState == ParrotState::WAITING_FOR_NET_TEST) {
        // Check for timeout
        if (_clock->isPast(_parrotStateStartMs + NET_TEST_TIMEOUT_MS)) {
            _log->info("No network diagnostic response in %d ms", NET_TEST_TIMEOUT_MS);
            _netTestResult.code = NET_TEST_TIMED_OUT;
            _parrotState = ParrotState::GREETING_0;
        }
    } 
    else if (_parrotState == ParrotState::GREETING_0) {
        // We only start after a bit of silence to address any initial
        // clicks or pops on key.
        if (_clock->isPast(_parrotStateStartMs + 250)) {
            // Create the speech that will be sent to the caller
            // (greeting.connected in the summary file)
            _bridge->_reloadParrotSummary();
            string lang, tag;
            ParrotSummary& summary = _speechSummary(lang, tag);
            const string prompt = summary.say("greeting.connected", _greetingValues());
            if (prompt.empty()) {
                // Nothing to say: straight on
                _parrotState = ParrotState::GREETING_1;
            } else {
                _requestSpeech(prompt, lang, tag, &summary == &_bridge->_parrotSummary ? "" :
                    _bridge->_parrotSummary.say("greeting.connected", _greetingValues()));
                // Wait for the TTS_END signal
                _parrotState = ParrotState::TTS_GREETING_0;
            }
            _parrotStateStartMs = _clock->time();
        }
    }
    else if (_parrotState == ParrotState::PLAYING_GREETING_0) {
        if (_playQueue.empty()) {
            _parrotState = ParrotState::GREETING_1;
            _parrotStateStartMs = _clock->time();
        }
    }
    else if (_parrotState == ParrotState::GREETING_1) {
        // Per Jason N8EI, we only start after a bit of silence to let 
        // the telemetry pass.
        if (_clock->isPast(_parrotStateStartMs + 
            (_parrotByCommand ? PARROT_COMMAND_PAUSE_MS : PARROT_GREETING_PAUSE_MS))) {
            // The "greeting" block of the summary file: by default the
            // authentication or network test result, the CODEC and "Ready
            // to record."
            _bridge->_reloadParrotSummary();
            string lang, tag;
            ParrotSummary& summary = _speechSummary(lang, tag);
            const string prompt = summary.say("greeting", _greetingValues());
            if (prompt.empty()) {
                // Nothing to say: the greeting is over
                _parrotState = ParrotState::PLAYING_GREETING_1;
            } else {
                // Queue a TTS request
                _requestSpeech(prompt, lang, tag, &summary == &_bridge->_parrotSummary ? "" :
                    _bridge->_parrotSummary.say("greeting", _greetingValues()));
                // Waiting for TTS_END
                _parrotState = ParrotState::TTS_GREETING_1;
            }
            _parrotStateStartMs = _clock->time();
        }
    }
    else if (_parrotState == ParrotState::PLAYING_GREETING_1) {
        if (_playQueue.empty()) {

            // Once the greeting has compelted we either wait for 
            // local audio activity to record/playback or we 
            // dump the call into the conference as a normal participant.
            if (!_bridge->_parrotConference) {
                _parrotState = ParrotState::WAITING_FOR_RECORD;
                _parrotStateStartMs = _clock->time();
            }  
            else {
                _enterNormalMode();
            }
        }
    }
    else if (_parrotState == ParrotState::WAITING_FOR_RECORD && _tx) {
        // Already transmitting (ex: talking as the greeting ended): from here
        _startRecording();
    }
    else if (_parrotState == ParrotState::PAUSE_AFTER_RECORD && _recordDraining &&
        (!_bridgeIn.isPlayoutPending() || _tx || 
         _clock->isPast(_parrotStateStartMs + RECORD_DRAIN_MAX_MS))) {
        // The end of the transmission is out of the jitter buffer (or another one
        // has started)
        _recordDraining = false;
        _log->info("Recorded to the end: %u ms", (unsigned)(_captureQueueDepth * BLOCK_PERIOD_MS));
    }
    else if (_parrotState == ParrotState::PAUSE_AFTER_RECORD && _recordDraining) {
        // (still coming out)
    }
    else if (_parrotState == ParrotState::PAUSE_AFTER_RECORD &&
        _clock->isPast(_parrotStateStartMs + 750) && 
        _recordLengthMs < _bridge->_parrotMinRecordMs) {
        // A kerchunk (too short to be anything): nothing is said or played. (A
        // long transmission with no sound in it isn't one: it gets "nothing heard".)
        _log->info("Record ignored (a %u ms transmission, under %u ms)", 
            (unsigned)_recordLengthMs, _bridge->_parrotMinRecordMs);
        _captureQueue = std::queue<PCM16Frame>();
        _captureQueueDepth = 0;
        _parrotState = ParrotState::WAITING_FOR_RECORD;
        _parrotStateStartMs = _clock->time();
    }
    else if (_parrotState == ParrotState::PAUSE_AFTER_RECORD) {
        if (_clock->isPast(_parrotStateStartMs + 750)) {

            // Make a vector of the capture queue for analysis
            std::vector<PCM16Frame> captureCopy;
            while (!_captureQueue.empty()) {
                captureCopy.push_back(_captureQueue.front());
                _captureQueue.pop();
            }

            // Analyze the recording for relevant stats
            LineParrot::AudioStats stats = LineParrot::analyzeRecording(captureCopy, 
                _bridge->_parrotToneDetect);
            if (stats.ctcss.found)
                _log->info("PL tone %.1f Hz (measured %.1f) at %.0f dBFS", stats.ctcss.toneHz, 
                    stats.ctcss.measuredHz, stats.ctcss.levelDb);
            if (stats.dcs.found)
                _log->info("DCS code %03o%s at %.0f dBFS", stats.dcs.code, 
                    stats.dcs.inverted ? " inverted" : "", stats.dcs.levelDb);

            const ParrotSummary::Values values = LineParrot::summaryValues(
                stats, _bridge->_parrotLevelThresholds, _remoteNodeNumber,
                _bridge->_parrotLevelFromAverage);

            // Re-queue the captured frames for the playback, from where the sound
            // starts (the analysis had all of it). At level 1 (very low) all of it is
            // played: what there is may be too quiet to count as sound anywhere (noise
            // with nothing on it), and the caller should hear that.
            const bool all = ParrotSummary::levelNumber(values.levelCategory) == 1;
            if (all || _captureFirstVad >= 0)
                for (size_t i = all ? 0 : (size_t)_captureFirstVad; i < captureCopy.size(); i++)
                    _captureQueue.push(captureCopy[i]);
            _log->info("Recording to play: %u ms%s", (unsigned)(_captureQueue.size() * BLOCK_PERIOD_MS),
                all ? " (all of it, level 1)" : "");

            // Capture the talker that was active during the recording
            _recordedTalkerId = _talkerId;

            // What will be said and played back, in the order that it is configured 
            // (the file may have been edited since the last time)
            _bridge->_reloadParrotSummary();
            string lang, tag;
            ParrotSummary& summary = _speechSummary(lang, tag);
            _summaryPieces = summary.build(values);
            // In another language: what to say in English instead, piece by piece,
            // if ElevenLabs can't be had (only if the pieces line up)
            vector<string> english;
            if (&summary != &_bridge->_parrotSummary) {
                // (with the levels' words: the translation has no sound files)
                for (const ParrotSummary::Piece& p : _bridge->_parrotSummary.build(values, false))
                    if (p.kind == ParrotSummary::Piece::TEXT)
                        english.push_back(p.text);
            }

            // Assert the talker
            setOutputTalkerId(PARROT_TALKER_ID);

            // Ask for the speech for all of the pieces of text now. They are made one 
            // after the other, and the TTS_END of each one moves on to the next.
            unsigned texts = 0;
            for (const ParrotSummary::Piece& p : _summaryPieces)
                if (p.kind == ParrotSummary::Piece::TEXT)
                    texts++;
            _summarySpeech.assign(texts, std::vector<PCM16Frame>());
            _summarySpeechDone = 0;
            if (english.size() != texts)
                english.assign(texts, "");
            unsigned textIx = 0;
            for (const ParrotSummary::Piece& p : _summaryPieces)
                if (p.kind == ParrotSummary::Piece::TEXT)
                    _requestTTS(Message::Type::TTS_REQ, p.text.c_str(), 0, 0, lang, tag, 
                        english[textIx++]);

            // Start playing: what doesn't need the speech goes out right away
            _startSummary();
        }
    }
    else if (_parrotState == ParrotState::PLAYING_AFTER_RECORD) {
        if (_summaryActive) {
            _feedSummary();
            // The speech didn't come: play what there is
            if (_summaryActive && _summaryWaitMs != 0 && 
                _clock->timeMs() > _summaryWaitMs + 20000) {
                _log->error("Timed out waiting for the speech for the summary");
                _summaryGiveUp = true;
                _feedSummary();
            }
            // Waiting for speech: keep transmitting
            if (_summaryActive && _playQueue.size() < 2) {
                const int16_t silence[BLOCK_SIZE_48K] = { 0 };
                _summaryPush(PCM16Frame(silence, BLOCK_SIZE_48K));
            }
        }
        // Switch between the parrot and the caller as the talker, when the audio gets there
        while (_summaryTalkerEventIx < _summaryTalkerEvents.size() && 
            _summaryFramesTotal - _playQueue.size() >= 
                _summaryTalkerEvents[_summaryTalkerEventIx].first) {
            setOutputTalkerId(_summaryTalkerEvents[_summaryTalkerEventIx].second ? 
                _recordedTalkerId.c_str() : PARROT_TALKER_ID);
            _summaryTalkerEventIx++;
        }
        _calToneTick();
        if (_playQueue.empty() && !_summaryActive && !_calTone) {
            _log->info("Play end");
            // TODO
            _parrotState = ParrotState::WAITING_FOR_RECORD;
            _parrotStateStartMs = _clock->time();
        }
    }
    else if (_parrotState == ParrotState::PLAYING_GOODBYE) {
        if (_playQueue.empty()) {
            _forceEnd();
        }
    }
}

void BridgeCall::_parrotOneSecTick() {
    // Check for timeout
    if (_parrotState == ParrotState::WAITING_FOR_RECORD) {
        if (_callMaxDurationMs != 0 &&
            _clock->isPastWindow(_callStartMs, _callMaxDurationMs)) {

            // (the session limit: not counted as a timeout in the stats, see
            // _normalOneSecTick)
            _log->info("Timing out call %u/%d", _lineId, _callId);

            requestTTS("Parrot session ended. Goodbye!");

            _parrotState = ParrotState::TTS_GOODBYE;
            _parrotStateStartMs = _clock->time();
        }
    }
}

// These are the places where we are waiting for the TTS to complete
void BridgeCall::_processParrotTTS_END(const Message& frame) {
    if (_parrotState == ParrotState::TTS_GREETING_0 ||
        _parrotState == ParrotState::TTS_GREETING_1 ||
        _parrotState == ParrotState::TTS_GOODBYE) {

            if (_parrotState == ParrotState::TTS_GREETING_0)
            _parrotState = ParrotState::PLAYING_GREETING_0;
        else if (_parrotState == ParrotState::TTS_GREETING_1)
            _parrotState = ParrotState::PLAYING_GREETING_1;
        else if (_parrotState == ParrotState::TTS_GOODBYE)
            _parrotState = ParrotState::PLAYING_GOODBYE;
        _parrotStateStartMs = _clock->time();
    }
    else if (_summaryActive && _summarySpeechDone < _summarySpeech.size()) {
        _summarySpeechDone++;
        _feedSummary();
    }
}

void BridgeCall::_loadSilenceMs(unsigned ms, std::queue<PCM16Frame>& queue) const {
    _loadSilence((ms + BLOCK_PERIOD_MS - 1) / BLOCK_PERIOD_MS, queue);
}

/**
 * Starts playing what comes after a recording: the wait for the radios to key up,
 * then the pieces in order as each one is ready (see _feedSummary).
 */
void BridgeCall::_startSummary() {
    _summaryRecording.clear();
    while (!_captureQueue.empty()) {
        _summaryRecording.push_back(_captureQueue.front());
        _captureQueue.pop();
    }
    // The level sounds, picked now
    _summaryLevelAudio.clear();
    _summaryLevelIx = 0;
    for (const ParrotSummary::Piece& p : _summaryPieces) {
        if (p.kind != ParrotSummary::Piece::LEVEL_AUDIO)
            continue;
        std::vector<PCM16Frame> frames;
        _bridge->loadParrotLevelAudio(p.level, frames);
        _summaryLevelAudio.push_back(std::move(frames));
    }
    _summaryTalkerEvents.clear();
    _summaryTalkerEventIx = 0;
    _summaryFramesTotal = 0;
    _summaryNext = 0;
    _summaryTextIx = 0;
    _summaryWaitMs = 0;
    _summaryGiveUp = false;
    _summaryCallerTalking = false;
    _summaryActive = true;

    // Nothing is said until the radios that we are transmitting to have had time to key up
    std::queue<PCM16Frame> delay;
    _loadSilenceMs(_bridge->_parrotSpeakDelayMs, delay);
    while (!delay.empty()) {
        _summaryPush(delay.front());
        delay.pop();
    }

    _parrotState = ParrotState::PLAYING_AFTER_RECORD;
    _parrotStateStartMs = _clock->time();
    _log->info("Playback start");
    _feedSummary();
}

/**
 * Puts the next pieces of the summary on the play queue, in order, as far as
 * they are ready: a piece of text waits for its speech.
 */
void BridgeCall::_feedSummary() {
    while (_summaryActive && _summaryNext < _summaryPieces.size()) {
        const ParrotSummary::Piece& p = _summaryPieces[_summaryNext];
        if (p.kind == ParrotSummary::Piece::TEXT && _summaryTextIx >= _summarySpeechDone &&
            !_summaryGiveUp) {
            if (_summaryWaitMs == 0)
                _summaryWaitMs = _clock->timeMs();
            return;
        }
        _summaryWaitMs = 0;
        // The talker that other nodes see is the caller while their recording plays
        const bool isAudio = (p.kind == ParrotSummary::Piece::AUDIO);
        if (isAudio != _summaryCallerTalking) {
            _summaryCallerTalking = isAudio;
            _summaryTalkerEvents.push_back(std::make_pair(_summaryFramesTotal, isAudio));
        }
        if (p.kind == ParrotSummary::Piece::TEXT) {
            if (_summaryTextIx < _summarySpeech.size())
                for (const PCM16Frame& f : _summarySpeech[_summaryTextIx])
                    _summaryPush(f);
            _summaryTextIx++;
        } else if (p.kind == ParrotSummary::Piece::AUDIO) {
            for (const PCM16Frame& f : _summaryRecording)
                _summaryPush(f);
        } else if (p.kind == ParrotSummary::Piece::LEVEL_AUDIO) {
            if (_summaryLevelIx < _summaryLevelAudio.size())
                for (const PCM16Frame& f : _summaryLevelAudio[_summaryLevelIx])
                    _summaryPush(f);
            _summaryLevelIx++;
        } else {
            std::queue<PCM16Frame> q;
            _loadSilenceMs(p.ms, q);
            while (!q.empty()) {
                _summaryPush(q.front());
                q.pop();
            }
        }
        _summaryNext++;
    }
    if (_summaryActive && _summaryNext >= _summaryPieces.size())
        _stopSummary();
}

/** Done with the summary (all of it is on the play queue, or it was dropped) */
void BridgeCall::_stopSummary() {
    _summaryActive = false;
    _summarySpeech.clear();
    _summarySpeechDone = 0;
    _summaryRecording.clear();
    _summaryLevelAudio.clear();
    _summaryWaitMs = 0;
}

void BridgeCall::requestTTS(const char* prompt, 
    unsigned preSilenceMs, unsigned postSilenceMs) {
    // The parrot waits a bit before it says anything, so that a radio that it is 
    // transmitting to has had time to key up
    if ((_mode == Mode::PARROT || _mode == Mode::LISTEN) && _bridge)
        preSilenceMs = std::max(preSilenceMs, _bridge->_parrotSpeakDelayMs);
    // The radio's speech can wait until nobody transmits
    if (_isSpeakingRadio() && _bridge->_radioSpeech.hold) {
        _sayLater(prompt, false);
        return;
    }
    _requestTTS(Message::Type::TTS_REQ, prompt, preSilenceMs, postSilenceMs);
}

void BridgeCall::scheduleAudio(const std::vector<PCM16Frame>* frames, uint32_t delayMs) {
    _scheduledAudio = (frames && !frames->empty()) ? frames : nullptr;
    _scheduledAudioMs = _clock->timeMs() + delayMs;
}

void BridgeCall::requestPlayFile(const char* fullFileName, 
    unsigned preSilenceMs, unsigned postSilenceMs) {
    _requestTTS(Message::Type::TTS_FILE_REQ, fullFileName, preSilenceMs, postSilenceMs);
}

ParrotSummary& BridgeCall::_speechSummary(string& language, string& tag) {
    language = _language.empty() ? "en" : _language;
    tag = _languageTag;
    ParrotSummary* s = _bridge->_parrotSummaryFor(language);
    if (s)
        return *s;
    // (the translation has gone since the call came up)
    language = "en";
    tag.clear();
    return _bridge->_parrotSummary;
}

void BridgeCall::_requestSpeech(const string& text, const string& language,
    const string& tag, const string& english) {
    unsigned preSilenceMs = 0;
    if ((_mode == Mode::PARROT || _mode == Mode::LISTEN || _mode == Mode::ECHO) && _bridge)
        preSilenceMs = _bridge->_parrotSpeakDelayMs;
    _requestTTS(Message::Type::TTS_REQ, text.c_str(), preSilenceMs, 0, language, tag, english);
}

void BridgeCall::_requestTTS(Message::Type type, const char* arg, 
    unsigned preSilenceMs, unsigned postSilenceMs, const string& language, const string& tag,
    const string& fallback) {
    PayloadTTS payload;
    // (UTF-8: never cut inside a character, which isn't UTF-8 any more)
    if (strlen(arg) >= sizeof(payload.req))
        _log->info("Speech text too long (%u bytes): only the first %u are said", 
            (unsigned)strlen(arg), (unsigned)sizeof(payload.req) - 1);
    amp::strcpyUtf8Limited(payload.req, arg, sizeof(payload.req));
    // (English is what the speech speaks anyway)
    if (language != "en")
        amp::strcpyUtf8Limited(payload.language, language.c_str(), sizeof(payload.language));
    amp::strcpyUtf8Limited(payload.tag, tag.c_str(), sizeof(payload.tag));
    amp::strcpyUtf8Limited(payload.fallback, fallback.c_str(), sizeof(payload.fallback));
    payload.preSilenceMs = preSilenceMs;
    payload.postSilenceMs = postSilenceMs;
    _ttsOutstanding++;
    _ttsAskedMs = _clock->timeMs();
    MessageWrapper req(type, 0, sizeof(payload), (const uint8_t*)&payload, 0, 0);
    req.setSource(_bridgeLineId, _sessionCallId);
    req.setDest(_ttsLineId, Message::BROADCAST);
    _sink->consume(req);
}

void BridgeCall::_loadAudioMessage(const Message& msg, std::queue<PCM16Frame>& queue) const {    

    assert(msg.getType() == Message::Type::TTS_AUDIO);
    assert(msg.getFormat() == CODECType::IAX2_CODEC_PCM_48K);
    assert(msg.size() == BLOCK_SIZE_48K * sizeof(int16_t));
    queue.push(PCM16Frame((const int16_t*)msg.body(), BLOCK_SIZE_48K));
}

void BridgeCall::_loadSilence(unsigned ticks, std::queue<PCM16Frame>& queue) const {    
    int16_t pcm48k[BLOCK_SIZE_48K];
    for (unsigned i = 0; i < BLOCK_SIZE_48K; i++)
        pcm48k[i] = 0;
    for (unsigned i = 0; i < ticks; i++)
        queue.push(PCM16Frame(pcm48k, BLOCK_SIZE_48K));
}

void BridgeCall::_loadAudio(const std::vector<PCM16Frame>& audio, std::queue<PCM16Frame>& queue) const {
    for (auto it = audio.begin(); it != audio.end(); it++) 
        queue.push(*it);
}

void BridgeCall::_loadCw(float amp, float hz, unsigned ticks, std::queue<PCM16Frame>& queue) {
    float toneOmega = 2.0f * 3.14159f * hz / 48000.0f;
    int16_t data[BLOCK_SIZE_48K];
    for (unsigned k = 0; k < ticks; k++) {
        for (unsigned i = 0; i < BLOCK_SIZE_48K; i++) {
            // We're using a continuous phase here to avoid glitches during 
            // frequency changes
            data[i] = (amp * cos(_tonePhi)) * 32767.0f;
            _tonePhi += toneOmega;
            _tonePhi = fmod(_tonePhi, 2.0f * 3.14159f);
        }
        // Pass into the output pipeline for transcoding, etc.
        queue.push(PCM16Frame(data, BLOCK_SIZE_48K));
    }
}

// The calibration tone (DTMF 4): a sine at AMP_PARROT_CAL_TONE_HZ and _DBFS until
// DTMF 4 again, or for AMP_PARROT_CAL_TONE_SEC. It fades in and out over 10 ms.
#define CAL_TONE_RAMP (BLOCK_SIZE_48K / 2)

void BridgeCall::_startCalTone() {
    // In place of whatever was being played or said
    _summaryActive = false;
    _playQueue = std::queue<PCM16Frame>();
    setOutputTalkerId(PARROT_TALKER_ID);
    _calTone = true;
    _calToneStopping = false;
    _calToneStartMs = _clock->timeMs();
    _calTonePhase = 0;
    _calToneSamples = 0;
    _parrotState = ParrotState::PLAYING_AFTER_RECORD;
    _parrotStateStartMs = _clock->time();
    _log->info("Calibration tone start (%.0f Hz, %.1f dBFS, up to %u s)", 
        _bridge->_parrotCalToneHz, _bridge->_parrotCalToneDbfs, 
        _bridge->_parrotCalToneMaxMs / 1000);
    _calToneTick();
}

void BridgeCall::_stopCalTone(bool now) {
    if (!_calTone)
        return;
    if (now) {
        _log->info("Calibration tone end");
        _calTone = _calToneStopping = false;
        _playQueue = std::queue<PCM16Frame>();
    } else
        _calToneStopping = true;
}

void BridgeCall::_calToneTick() {
    if (!_calTone)
        return;
    if (!_calToneStopping && 
        _clock->timeMs() >= _calToneStartMs + _bridge->_parrotCalToneMaxMs) {
        _log->info("Calibration tone end (after %u s)", _bridge->_parrotCalToneMaxMs / 1000);
        _calToneStopping = true;
    }
    const double amp = pow(10.0, _bridge->_parrotCalToneDbfs / 20.0) * 32767.0;
    const double w = 2.0 * M_PI * _bridge->_parrotCalToneHz / 48000.0;
    // A block or two ahead
    while (_calTone && _playQueue.size() < 2) {
        int16_t data[BLOCK_SIZE_48K];
        for (unsigned i = 0; i < BLOCK_SIZE_48K; i++) {
            double env = 1.0;
            if (_calToneSamples < CAL_TONE_RAMP)
                env = 0.5 - 0.5 * cos(M_PI * _calToneSamples / CAL_TONE_RAMP);
            // The last block: fades out, then nothing
            if (_calToneStopping)
                env *= i < CAL_TONE_RAMP ? 0.5 + 0.5 * cos(M_PI * i / CAL_TONE_RAMP) : 0.0;
            data[i] = (int16_t)lround(amp * env * sin(_calTonePhase));
            _calTonePhase = fmod(_calTonePhase + w, 2.0 * M_PI);
            _calToneSamples++;
        }
        _playQueue.push(PCM16Frame(data, BLOCK_SIZE_48K));
        if (_calToneStopping)
            _calTone = _calToneStopping = false;
    }
}

void BridgeCall::_loadWhite(float amp, unsigned ticks, std::queue<PCM16Frame>& queue) const {

    // Generates float values in the range [-1.0, 1.0).
    std::uniform_real_distribution<float> dist(-1.0f, 1.0f);

    int16_t data[BLOCK_SIZE_48K];
    for (unsigned k = 0; k < ticks; k++) {
        for (unsigned i = 0; i < BLOCK_SIZE_48K; i++) {
            // We're using a continuous phase here to avoid glitches during 
            // frequency changes
            data[i] = (amp * dist(gen) * 32767.0f);
        }
        // Pass into the output pipeline for transcoding, etc.
        queue.push(PCM16Frame(data, BLOCK_SIZE_48K));
    }
}

void BridgeCall::_loadSweep(std::queue<PCM16Frame>& queue) {    
    // Alternating intro
    for (unsigned i = 0; i < 8; i++) {
        _loadCw(0.5, 400, 2, queue);
        _loadCw(0.5, 800, 2, queue);
    }
    // Up to the CODEC's Nyquist limit. 48K CODECs (ex: Opus) stop at 20 kHz,
    // the top of the audio band (and Opus fullband).
    const unsigned rate = codecSampleRate(_bridgeIn.getCodec());
    unsigned upperHz = 4000;
    if (rate >= 48000)
        upperHz = 20000;
    else if (rate >= 16000)
        upperHz = 8000;
    // Sweep, 100 Hz steps of 100ms each. The step stays the same for all
    // CODECs so that test equipment can follow it; wider CODECs just run
    // longer (20 seconds at 48K).
    for (unsigned f = 0; f < upperHz; f += 100)
        _loadCw(0.5, f, 5, queue);
}

// ====== PROGRAM MODE ======================================================

void BridgeCall::_enterProgramMode() {

    _mode = Mode::PROGRAM;

    _programSteps.clear();

    int loadRc = amp::ProgramUtils::loadProgramStandard(getenv("AMP_PROGRAM_ROOT"), 
        15000, 5000, _programSteps);
    if (loadRc != 0) {
        _log->error("Failed to load program from %s %d", getenv("AMP_PROGRAM_ROOT"), loadRc);
        _programSetState(ProgramState::PROGRAM_ERROR);
    } else {
        _programStepPtr = 0;
        _programSetState(ProgramState::PROGRAM_INIT);
    }
}

void BridgeCall::_programAudioRateTick(uint32_t tickMs) {
    if (_programState == ProgramState::PROGRAM_INIT) {
        _programSetState(ProgramState::PROGRAM_PRE);
    }
    else if (_programState == ProgramState::PROGRAM_PRE) {
        // Any more steps?  
        if (_programStepPtr == _programSteps.size()) {
            _programSetState(ProgramState::PROGRAM_DONE);
        }
        else {
            ProgramStep& step = _programSteps[_programStepPtr];

            if (step.type == ProgramStep::StepType::FILE) {
                _log->info("Program step %u play file %s", _programStepPtr, step.arg0.c_str());
                // Queue up the TTS request for this step
                requestPlayFile(step.arg0.c_str(), 1000, 0);
                _programSetState(ProgramState::PROGRAM_TTS);
            }
            else if (step.type == ProgramStep::StepType::TTS) {
                _log->info("Program step %u TTS %s", _programStepPtr, step.arg0.c_str());
                // Queue up the TTS request for this step
                requestTTS(step.arg0.c_str(), 1000, 0);
                _programSetState(ProgramState::PROGRAM_TTS);
            }
            else if (step.type == ProgramStep::StepType::PAUSE) {
                _log->info("Program step %u pause %u", _programStepPtr, step.intervalMs);
                _programPauseIntervalMs = step.intervalMs;
                _programSetState(ProgramState::PROGRAM_PAUSED);
            }

            // Advance program counter
            _programStepPtr++;
        }
    }
    else if (_programState == ProgramState::PROGRAM_PLAY) {
        // Is the last TTS request finished playing?
        if (_playQueue.empty()) 
            _programSetState(ProgramState::PROGRAM_PRE);
    }
    else if (_programState == ProgramState::PROGRAM_ERROR_PLAY) {
        // Is the last TTS request finished playing?
        if (_playQueue.empty()) 
            _programSetState(ProgramState::PROGRAM_DONE);
    }
    else if (_programState == ProgramState::PROGRAM_PAUSED) {
        // Is pause finished playing?
        if (_clock->isPastWindow(_programStateStartMs, _programPauseIntervalMs))
            _programSetState(ProgramState::PROGRAM_PRE);
    }
    else if (_programState == ProgramState::PROGRAM_DONE) {

        _log->info("Program done");

        // ###
        // Request to have the call killed on the IAX side
        MessageEmpty msg(Message::Type::SIGNAL, Message::SignalType::CALL_TERMINATE, 
            0, tickMs * 1000);
        msg.setSource(LINE_ID, CALL_ID);
        msg.setDest(_lineId, _callId);
        _bridgeOut.consume(msg);

        reset();
    }
    else if (_programState == ProgramState::PROGRAM_ERROR) {
        requestTTS("This program is invalid.", 1000, 0);
        _programSetState(ProgramState::PROGRAM_ERROR_TTS);
    }

}

void BridgeCall::_programSetState(ProgramState state) {
    _programState = state;
    _programStateStartMs = _clock->timeMs();
}

void BridgeCall::_processProgramTTS_END() {
    if (_programState == ProgramState::PROGRAM_TTS)
        _programSetState(ProgramState::PROGRAM_PLAY);
    else if (_programState == ProgramState::PROGRAM_ERROR_TTS)
        _programSetState(ProgramState::PROGRAM_ERROR_PLAY);
}
    }
}
