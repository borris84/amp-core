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
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <random>
#include <iostream>
#include <cstring> 
#include <thread>

#include "kc1fsz-tools/Log.h"
#include "kc1fsz-tools/Clock.h"

#include "Bridge.h"
#include "NodeDatabase.h"
#include "IAX2Util.h"
#include "LinkList.h"
#include "Utf8.h"

using namespace std;

namespace kc1fsz {
    namespace amp {

Bridge::Bridge(Log& log, Log& traceLog, Clock& clock, MessageConsumer& bus, 
    BridgeCall::Mode defaultMode, 
    unsigned lineId, unsigned ttsLineId, unsigned netTestLineId, 
    const char* netTestBindAddr,
    unsigned networkDestLineId, unsigned statsLineId,
    unsigned simpleTtsLineId,
    BridgeCall* callSpace, unsigned callSpaceLen, bool parrotConference)
:   _log(log),
    _traceLog(traceLog),
    _clock(clock),
    _bus(bus),
    _defaultMode(defaultMode),
    _lineId(lineId),
    _ttsLineId(ttsLineId),
    _netTestLineId(netTestLineId),
    _networkDestLineId(networkDestLineId),
    _statsLineId(statsLineId),
    _simpleTtsLineId(simpleTtsLineId),
    _calls(callSpace, callSpaceLen),
    _parrotConference(parrotConference) { 

    // One-time (static) setup of all calls. Calls start numbering
    // at 2 to avoid any confusion with 0 and 1.
    for (unsigned i = 0; i < callSpaceLen; i++)
        callSpace[i].init(this, &log, &traceLog, &clock, &_bus, 
            _lineId, i + 2, _ttsLineId, _netTestLineId, netTestBindAddr);
    // (for the parrot's DTMF 3)
    BridgeCall::initializeWhiteNoise();
}

void Bridge::reset() {
    _calls.visitAll(RESET_VISITOR);
    _lastCallListChangeMs = 0;
    _statusMessageText.clear();
    _statusMessageUpdateMs = 0;
    _statusMessageLevel = 0;
    _maxTickUs = 0;
}

unsigned Bridge::getCallCount() const {
    return _calls.countIf(ACTIVE_PRED);
}

unsigned Bridge::getCallCount(unsigned lineId) const {
    return _calls.countIf([lineId](const BridgeCall& c) { 
        return c.isActive() && c.getLineId() == lineId; });
}

unsigned Bridge::getListenerCount(unsigned lineId) const {
    return _calls.countIf([lineId](const BridgeCall& c) { 
        return c.isActive() && c.getLineId() == lineId && !c.isMonitor(); });
}

void Bridge::setLocalNodeNumber(const char* nodeNumber) { 
    if (_nodeNumber == nodeNumber)
        return;
    _log.info("Bridge node number %s", nodeNumber);
    _nodeNumber = nodeNumber; 
}

void Bridge::setKerchunkFilterNodes(std::vector<std::string> nodes) {
    _kerchunkFilterNodes = nodes;
}

void Bridge::setKerchunkFilterDelayMs(unsigned ms) {
    _kerchunkFilterDelayMs = ms;
}

void Bridge::setGreeting(const char* greeting) { 
    if (greeting)
        _greetingText = greeting; 
    else 
        _greetingText.clear();
}

void Bridge::setAppGreetingAudio(const std::vector<PCM16Frame>* frames, unsigned delayMs) {
    _appGreetingAudio = (frames && !frames->empty()) ? frames : nullptr;
    _appGreetingDelayMs = delayMs;
}

void Bridge::setParrotListen(bool enabled, const char* prompt, float duckDb) {
    _parrotListenEnabled = enabled;
    _parrotListenPrompt = prompt ? prompt : "";
    if (duckDb < 0)
        duckDb = -duckDb;
    _parrotListenDuckGain = std::pow(10.0f, -duckDb / 20.0f);
}

bool Bridge::setParrotArchive(const char* dir) {
    if (dir == nullptr || dir[0] == 0)
        return false;
    auto archive = std::make_unique<WavArchive>(_log);
    std::string err;
    if (!archive->start(dir, err)) {
        _log.error("Not archiving: %s", err.c_str());
        return false;
    }
    _archive = std::move(archive);
    _log.info("Archiving what callers send to the parrot in %s", dir);
    return true;
}

void Bridge::setParrotSummaryFile(const char* fileName) {
    if (fileName == nullptr || fileName[0] == 0)
        return;
    _parrotSummaryPath = fileName;
    std::string err;
    if (_parrotSummary.loadFile(fileName, err))
        _log.info("Parrot summary loaded from %s", fileName);
    else
        _log.error("Parrot summary %s: %s", fileName, err.c_str());
}

// The ping sentence of the greeting: the summary file's greeting.ping, which 
// this changes the built-in wording of ({ms} is the ping time)
void Bridge::setParrotPingText(const char* text) {
    if (text == nullptr || text[0] == 0)
        return;
    std::string t = text;
    size_t at;
    while ((at = t.find("{ms}")) != std::string::npos)
        t.replace(at, 4, "{ping_ms}");
    std::string err;
    if (!_parrotSummary.setDefaultBlock("greeting.ping", t, err))
        _log.error("AMP_PARROT_PING_TEXT: %s", err.c_str());
}

void Bridge::setParrotLevelAudioDir(const char* dir) {
    _parrotLevelAudioDir = dir ? dir : "";
    if (_parrotLevelAudioDir.empty()) {
        _parrotSummary.setLevelAudio(nullptr);
        return;
    }
    _parrotSummary.setLevelAudio([this](int level) { 
        return !_parrotLevelAudioFiles(level).empty(); });
    for (int n = 0; n <= 6; n++)
        _log.info("Level %d sounds: %u file(s) in %s/%d", n, 
            (unsigned)_parrotLevelAudioFiles(n).size(), _parrotLevelAudioDir.c_str(), n);
}

std::vector<std::string> Bridge::_parrotLevelAudioFiles(int level) const {
    std::vector<std::string> r;
    if (_parrotLevelAudioDir.empty() || level < 0 || level > 6)
        return r;
    std::error_code ec;
    const std::filesystem::path d = std::filesystem::path(_parrotLevelAudioDir) / std::to_string(level);
    for (const auto& e : std::filesystem::directory_iterator(d, ec)) {
        if (e.is_regular_file(ec) && e.path().extension() == ".s48" && e.file_size(ec) >= 2)
            r.push_back(e.path().string());
    }
    std::sort(r.begin(), r.end());
    return r;
}

bool Bridge::loadParrotLevelAudio(int level, std::vector<PCM16Frame>& out) {
    out.clear();
    const std::vector<std::string> files = _parrotLevelAudioFiles(level);
    if (files.empty())
        return false;
    static std::mt19937 rng(std::random_device{}());
    size_t ix = rng() % files.size();
    // Not the same one twice in a row, if there are others
    if (files.size() > 1 && files[ix] == _parrotLevelAudioLast[level])
        ix = (ix + 1 + rng() % (files.size() - 1)) % files.size();
    _parrotLevelAudioLast[level] = files[ix];
    std::ifstream f(files[ix], std::ios::binary);
    if (!f.is_open()) {
        _log.error("Can't read %s", files[ix].c_str());
        return false;
    }
    // 48 kHz 16-bit little-endian, at most 60 seconds
    const size_t maxSamples = 48000 * 60;
    std::vector<int16_t> pcm;
    uint8_t b[2];
    while (pcm.size() < maxSamples && f.read((char*)b, 2))
        pcm.push_back((int16_t)(b[0] | (b[1] << 8)));
    for (size_t i = 0; i < pcm.size(); i += BLOCK_SIZE_48K) {
        int16_t frame[BLOCK_SIZE_48K] = { 0 };
        const size_t n = std::min((size_t)BLOCK_SIZE_48K, pcm.size() - i);
        std::copy(pcm.begin() + i, pcm.begin() + i + n, frame);
        out.push_back(PCM16Frame(frame, BLOCK_SIZE_48K));
    }
    _log.info("Level %d sound: %s (%u ms)", level, files[ix].c_str(), 
        (unsigned)(pcm.size() / 48));
    return !out.empty();
}

void Bridge::_reloadParrotSummary() {
    std::string err;
    if (_parrotSummary.reloadIfChanged(err))
        _log.info("Parrot summary loaded again");
    else if (!err.empty())
        _log.error("Parrot summary not changed: %s", err.c_str());
}

// parrot-summary.json -> parrot-summary.fr.json
static std::string translationPath(const std::string& path, const std::string& language) {
    const size_t slash = path.find_last_of('/');
    const size_t dot = path.find_last_of('.');
    if (dot != std::string::npos && (slash == std::string::npos || dot > slash))
        return path.substr(0, dot) + "." + language + path.substr(dot);
    return path + "." + language;
}

ParrotSummary* Bridge::_parrotSummaryFor(const std::string& language) {
    if (language.empty() || language == "en")
        return &_parrotSummary;
    if (_parrotSummaryPath.empty())
        return nullptr;
    const std::string path = translationPath(_parrotSummaryPath, language);
    const std::string name = path.substr(path.find_last_of('/') + 1);
    ParrotTranslation& t = _parrotTranslations[language];
    std::string err, state;
    bool loaded;
    if (!t.summary) {
        t.summary = std::make_unique<ParrotSummary>();
        loaded = t.summary->loadFile(path, err);
    } else
        loaded = t.summary->reloadIfChanged(err);
    if (loaded)
        t.err.clear();
    else if (!err.empty())
        t.err = err.rfind("can't read", 0) == 0 ? "" : err;
    if (loaded || (!err.empty() && err.rfind("can't read", 0) != 0))
        _log.info("Parrot summary (%s): %s %s", language.c_str(), name.c_str(), 
            loaded ? "read" : ("not read: " + err).c_str());
    bool usable = false;
    if (t.summary->fileBlocks().empty())
        state = t.err.empty() ? "there is no " + path : name + ": " + t.err;
    else {
        const std::vector<std::string> missing = t.summary->missingFrom(_parrotSummary);
        if (!missing.empty()) {
            state = name + " doesn't have";
            for (size_t i = 0; i < missing.size() && i < 8; i++)
                state += (i ? ", " : " ") + missing[i];
            if (missing.size() > 8)
                state += " and " + std::to_string(missing.size() - 8) + " more";
        } else {
            usable = true;
            state = "loaded from " + path + (t.err.empty() ? "" : " (the last good one: " + t.err + ")");
        }
    }
    if (state != t.state) {
        // (a log line is at most 127 characters)
        _log.info("Parrot summary (%s): %s", language.c_str(), state.c_str());
        if (!usable)
            _log.info("Parrot summary (%s): callers who speak it get English", language.c_str());
        t.state = state;
    }
    return usable ? t.summary.get() : nullptr;
}

void Bridge::setParrotLevelThresholds(std::vector<int>& thresholds) {
    _parrotLevelThresholds = thresholds;
}

vector<string> Bridge::getConnectedNodes() const {
    vector<string> result;
    _visitActiveCalls(
        [&result](const BridgeCall& call) { 
            result.push_back(call.getRemoteNodeNumber());
            return true;
        }
    );
    return result;
}

string Bridge::addSpaces(const char* text) {
    string result;
    for (unsigned i = 0; i < strlen(text); i++) {
        if (i > 0)
            result += " ";
        result += text[i];
    }
    return result;
}

string Bridge::sayNode(const string& node, const char* kind) const {
    const string number = kind + addSpaces(node.c_str());
    NodeDatabase::Info info;
    if (!_radioSpeech.on || _radioSpeech.names == RadioSpeech::Names::NODE || !_dialList ||
        !_dialList->find(node, info) || info.call.empty())
        return number;
    // A call sign is spelled. (Some of the list isn't one, ex: a name)
    bool letters = false, digits = false, other = false;
    for (unsigned char c : info.call) {
        letters |= isalpha(c) != 0;
        digits |= isdigit(c) != 0;
        other |= !isalnum(c);
    }
    string call = info.call.substr(0, 40);
    if (letters && digits && !other && call.size() <= 8) {
        for (char& c : call)
            c = toupper((unsigned char)c);
        call = addSpaces(call.c_str());
    }
    return _radioSpeech.names == RadioSpeech::Names::CALL ? call : call + ", " + number + ",";
}

// The speech for everybody is asked for with this instead of a call's number (they start at 2)
#define SAY_ALL_CALL_ID (1)
// More than this many aren't kept
#define SAY_ALL_MAX (10)
// The speech never came
#define SAY_ALL_TIMEOUT_MS (60000)

void Bridge::sayWhenClear(const string& text, unsigned maxWaitMs) {
    lock_guard<mutex> l(_sayAllMutex);
    if (_sayAll.size() < SAY_ALL_MAX)
        _sayAll.push_back({ text, maxWaitMs });
}

void Bridge::_sayAllTick() {
    if (_sayAllAsked && _clock.timeMs() < _sayAllAskedMs + SAY_ALL_TIMEOUT_MS)
        return;
    PayloadTTS payload;
    {
        lock_guard<mutex> l(_sayAllMutex);
        if (_sayAllAsked && !_sayAll.empty())
            _sayAll.pop_front();
        _sayAllAsked = false;
        if (_sayAll.empty() || !_playback)
            return;
        strcpyUtf8Limited(payload.req, _sayAll.front().text.c_str(), sizeof(payload.req));
    }
    _sayAllAsked = true;
    _sayAllAskedMs = _clock.timeMs();
    _sayAllPcm.clear();
    MessageWrapper req(Message::Type::TTS_REQ, 0, sizeof(payload), (const uint8_t*)&payload, 0, 0);
    req.setSource(_lineId, SAY_ALL_CALL_ID);
    req.setDest(_ttsLineId, Message::BROADCAST);
    _bus.consume(req);
}

void Bridge::_sayAllSpeech(const Message& msg) {
    if (!_sayAllAsked)
        return;
    if (msg.getType() == Message::Type::TTS_AUDIO) {
        const int16_t* pcm = (const int16_t*)msg.body();
        _sayAllPcm.insert(_sayAllPcm.end(), pcm, pcm + msg.size() / 2);
        return;
    }
    SayAll s;
    {
        lock_guard<mutex> l(_sayAllMutex);
        s = _sayAll.front();
        _sayAll.pop_front();
    }
    _sayAllAsked = false;
    if (_playback)
        _playback->addHeld("\"" + s.text + "\"", _sayAllPcm, s.maxWaitMs);
    _sayAllPcm.clear();
}

void Bridge::_connectEvent(const BridgeCall& call, bool up) {
    if (!_connectTap)
        return;
    ConnectEvent e;
    e.up = up;
    e.node = call.getRemoteNodeNumber();
    e.ip = call.getPeerIp();
    e.outbound = call.isOriginated();
    e.app = call.isAppClient();
    e.echoLink = _echoLinkLineId != 0 && call._lineId == _echoLinkLineId;
    _connectTap(e);
}

// Nobody has transmitted for this long: speech that waits for that can start. (Longer
// than a courtesy tone takes to come.)
#define SPEECH_CLEAR_MS (1000)

bool Bridge::_speechMustWait() const {
    return _radioSpeech.hold && _clock.timeMs() < _talkMs + SPEECH_CLEAR_MS;
}

// The longest text message that is read, in bytes
#define MESSAGE_MAX_LEN (300)

/** @param text "<from> <to> <text>", from anyone who is connected */
void Bridge::_textMessage(const string& text) {
    const size_t a = text.find(' ');
    const size_t b = a == string::npos ? a : text.find(' ', a + 1);
    if (b == string::npos)
        return;
    string from = text.substr(0, min(a, (size_t)16)), say;
    const string to = text.substr(a + 1, b - a - 1);
    for (unsigned char c : from)
        if (!isalnum(c) && c != '-' && c != '*')
            return;
    for (unsigned char c : text.substr(b + 1))
        say += c < ' ' || c == 0x7f ? ' ' : (char)c;
    if (say.find_first_not_of(' ') == string::npos || (to != "0" && to != _nodeNumber))
        return;
    if (say.size() > MESSAGE_MAX_LEN) {
        size_t n = MESSAGE_MAX_LEN;
        // (not inside a character)
        while (n > 0 && ((unsigned char)say[n] & 0xC0) == 0x80)
            n--;
        say.resize(n);
    }
    _log.info("Text message from %s: %s", from.c_str(), say.c_str());
    if (!_radioSpeech.on || !_radioSpeech.messages)
        return;
    const bool number = from.find_first_not_of("0123456789") == string::npos;
    if (!number) {
        // An EchoLink call sign (ex: N2DYI-L) or conference (*NAME*)
        from = from.substr(0, from.find('-'));
        erase(from, '*');
    }
    const bool call = !number && from.find_first_of("0123456789") != string::npos;
    say = "Message from " + (number ? sayNode(from, "node ") : call ? addSpaces(from.c_str()) : from) + 
        ": " + say;
    _calls.visitIf(
        [&say](BridgeCall& c) { c.sayMessage(say); return true; },
        [](const BridgeCall& c) { return c.isActive() && c.isNormal() && c._isRadio(); });
}

uint64_t Bridge::getStatusDocStampMs() const {

    // The idea here is to find the maximum change stamp of any of
    // the possibly dynamic elements of the Bridge.
    uint64_t maxStampMs = _lastCallListChangeMs;
    maxStampMs = max(maxStampMs, _statusMessageUpdateMs);

    // Check each call for more recent activity
    _visitActiveCalls(
        [&maxStampMs](const BridgeCall& call) { 
            maxStampMs = max(call.getStatusDocStampMs(), maxStampMs);
            return true;
        }
    );

    return maxStampMs;
}

json Bridge::getStatusDoc() const {

    json root;

    root["stamp"] = getStatusDocStampMs();

    // Bridge-level status message
    json o2;
    o2["text"] = _statusMessageText;
    o2["level"] = _statusMessageLevel;
    o2["stamp"] = _statusMessageUpdateMs;

    root["message"] = o2;

    // Call-level status
    auto calls = json::array();

    _visitActiveCalls(
        [&calls](const BridgeCall& call) { 
            // Enforce a limit to prevent a giant document
            if (calls.size() < 16) {
                calls.push_back(call.getStatusDoc());
                return true;
            } 
            else {
                return false;
            }
        }
    );

    root["calls"] = calls;

    return root;
}

json Bridge::getLevelsDoc() const {
    json levels;
    // Find the first call that has audio levels to provide.
    // TODO: The logic here needs work.
    _calls.visitIf(
        // Visitor
        [&levels](const BridgeCall& call) { 
            levels = call.getLevelsDoc();
            // Stop on the first hit
            return false;
        },
        // Predicate
        [](const BridgeCall& s) { return s.hasAudioLevels(); }
    );
    return levels;
}

void Bridge::consume(const Message& msg) {

    if (msg.isSignal(Message::SignalType::CALL_MESSAGE)) {
        _textMessage(string((const char*)msg.body(), strnlen((const char*)msg.body(), msg.size())));
        return;
    }

    if (msg.isSignal(Message::SignalType::LINK_NEWS)) {
        for (unsigned i = 0; i < _calls.size(); i++)
            if (_calls[i].isActive() && _calls[i].belongsTo(msg)) {
                _farHeard(_calls[i], string((const char*)msg.body(), strnlen((const char*)msg.body(), msg.size())));
                break;
            }
        return;
    }

    // This signal is generated when a call that was originated from this 
    // node fails to establish.
    // Text from another hub on a trunk call
    if (msg.isSignal(Message::SignalType::CALL_TEXT)) {
        for (unsigned i = 0; i < _calls.size(); i++)
            if (_calls[i].isActive() && _calls[i].belongsTo(msg) && _calls[i].isTrunk()) {
                std::string text((const char*)msg.body(), msg.size());
                text = text.c_str();
                _trunkText(_calls[i], text);
                _broadcastText(_calls[i], text);
                break;
            }
        return;
    }

    if (msg.isSignal(Message::SignalType::CALL_FAILED)) {   

        PayloadCallFailed payload;
        assert(msg.size() == sizeof(payload));
        memcpy(&payload, msg.body(), sizeof(payload));
        _linkCallFailed(payload.targetNumber);

        // Announce the failure connection to all of the *other* active calls
        // who may have commanded this connection.
        string prompt = "Unable to connect to ";
        // Make sure the target isn't too long since we're speaking this
        string target = payload.targetNumber;
        if (target.length() > 10)
            target = target.substr(0, 10);
        prompt += sayNode(target, "node ");
        prompt += ". ";
        prompt += payload.message;
        prompt += ". ";
        
        // (not a permanent link that isn't there: it is tried again and again)
        LinksFile::Link link;
        const bool forRadio = _radioSpeech.on && _radioSpeech.all && 
            !(_links && _links->find(LinksFile::nodeOf(payload.targetNumber), link));
        
        _calls.visitIf(
            // Visitor
            [&prompt](BridgeCall& call) { 
                call.requestTTS(prompt.c_str());
                return true;
            },
            // Predicate
            [&msg, forRadio](const BridgeCall& c) { 
                return c.isActive() && 
                    // Make sure this is a normal conference node (not a parrot)
                    c.isNormal() && !c.isBackdoor() &&
                    // Make sure this is a call that has been involved in
                    // recent command activity.
                    (c.isRecentCommander() || (forRadio && c._isRadio()));
            }
        );

        // Build a message for display on the UI
        char msg[128];
        snprintf(msg, sizeof(msg), "Call to %s failed: %s",
            payload.targetNumber, payload.message);

        _statusMessageText = msg;
        _statusMessageUpdateMs = _clock.timeMs();
        _statusMessageLevel = 2;
    } 
    else if (msg.isSignal(Message::SignalType::CALL_START)) {        

        _lastCallListChangeMs = _clock.timeUs() / 1000;

        // Remove old/existing session for this call (if any)
        _calls.visitIf(
            // Visitor
            RESET_VISITOR,
            // Predicate
            [this, &msg](const BridgeCall& s) { return s.belongsTo(msg); }
        );
        
        // Add new session for this call
        // #### TODO: CONSIDER POSITIVE ACK ON ACCEPTED CALL AND ELIMINATE
        // #### THE NACK CASE BELOW.
        int newIndex = _calls.firstIndex([](const BridgeCall& s) { return !s.isActive(); });
        if (newIndex == -1) {
            _log.info("Max sessions, rejecting call %d", msg.getSourceCallId());
            // #### TODO: NEED TO TEST THIS AFTER RACE CONDITION IS RESOLVED
            MessageEmpty msg(Message::Type::SIGNAL, Message::SignalType::CALL_TERMINATE,
                0, _clock.time());
            msg.setDest(msg.getSourceBusId(), msg.getSourceCallId());
            //_bus.consume(msg);
        }
        else {                
            PayloadCallStart payload;
            assert(msg.size() == sizeof(payload));
            memcpy(&payload, msg.body(), sizeof(payload));

            // (Connect on the web page doesn't come through ilink())
            if (payload.originated && !payload.permanent && !payload.trunk && 
                msg.getSourceBusId() == _networkDestLineId)
                _lastLinkNode = payload.remoteNumber;

            _log.info("Call %u:%u started node %s CODEC %016llX, jb bypass %d, echo %d, echo gain %f (dB), IP validated %d", 
                msg.getSourceBusId(),
                msg.getSourceCallId(), 
                payload.remoteNumber, 
                (unsigned long long)payload.codec, 
                payload.bypassJitterBuffer,
                payload.echo, 
                payload.echoGainDb,
                payload.sourceAddrValidated);

            // Check to see if this node should be using the kerchunk filter
            string remoteNodeNumber = payload.remoteNumber;
            auto it = std::find(_kerchunkFilterNodes.begin(), _kerchunkFilterNodes.end(),
                remoteNodeNumber);
            bool useKerchunkFilter = it != _kerchunkFilterNodes.end();
            if (useKerchunkFilter)
                _log.info("Enabling kerchunk filter, delay %u ms", 
                    _kerchunkFilterDelayMs);

            // Here we are converting the gain from a dB float to 
            // a q11 fixed integer format.
            float echoGain = std::pow(10.0f, (payload.echoGainDb / 20.0f));
            int16_t echoGainQ11 = echoGain * 2048.0f;

            BridgeCall& call = _calls.at(newIndex);
            call.setup(msg.getSourceBusId(), msg.getSourceCallId(), 
                payload.startMs, payload.codec, payload.bypassJitterBuffer, 
                payload.echo, 
                echoGainQ11,
                payload.sourceAddrValidated, _defaultMode, 
                payload.remoteNumber, payload.permanent, useKerchunkFilter,
                _kerchunkFilterDelayMs);
            call.setAppClient(payload.appClient);
            call.setBackdoor(payload.backdoor);
            call.setPeer(payload.peerIp, payload.peerPort, payload.originated);
            call.setTrunk(payload.trunk, payload.trunkChannel);
            // EchoLink stations: the limiter (AMP_ECHOLINK_LIMITER), both ways
            call.setLimiter(_echoLinkLimiter && _echoLinkLineId != 0 && 
                msg.getSourceBusId() == _echoLinkLineId, _echoLinkLimiterDb);
            if (payload.trunkChannel) {
                // A channel call from/to another hub goes straight into its channel
                if (payload.trunkChannel > _maxChannel) {
                    _log.info("Channel call from %s for channel %u, but the channels are 1 to %u: dropped",
                        payload.remoteNumber, (unsigned)payload.trunkChannel, _maxChannel);
                    _dropCallOf(call);
                } else
                    call._channel = payload.trunkChannel;
            }
            _linkCallStarted(call);
            if (_connectTap && !payload.permanent && !payload.trunkChannel) {
                _connectEvent(call, true);
                call.setConnectLogged(true);
            }

            // Play the greeting to the new caller, but not for calls that 
            // we originated in the first place
            // (a back door call gets nothing: no telemetry)
            if (!payload.originated && call.isNormal() && !payload.trunk && !payload.backdoor) {
                // (the caller hears the conference when its greetings are over)
                if (!_greetingText.empty()) {
                    call.requestTTS(_greetingText.c_str());
                    call.holdForGreeting(_clock.timeMs());
                }
                // App callers can get a sound file after a delay (like ASL3)
                if (payload.appClient && _appGreetingAudio) {
                    call.scheduleAudio(_appGreetingAudio, _appGreetingDelayMs);
                    call.holdForGreeting(_clock.timeMs() + _appGreetingDelayMs);
                }
                // ... or words, when there's no sound file (filled in when spoken)
                else if (payload.appClient && (!_appGreetingText.empty() || !_appGreetingTextAlone.empty())) {
                    _pendingGreetings.push_back({ call._lineId, (unsigned)call._callId, 
                        _clock.timeMs() + _appGreetingTextDelayMs });
                    call.holdForGreeting(_clock.timeMs() + _appGreetingTextDelayMs);
                }
            } 

            // Announce the new connection to all of the *other* active calls
            // who may have commanded this connection (if announcements are on)
            const bool forRadio = _radioSpeech.on && _radioSpeech.all && msg.getSourceBusId() == _networkDestLineId &&
                !payload.backdoor && !payload.trunk;
            if (forRadio)
                _farDrop();
            string prompt = sayNode(payload.remoteNumber, payload.appClient ? "User " : "Node ");
            prompt += " connected.";
            
            if (_linkAnnouncements) _calls.visitIf(
                // Visitor
                [&prompt](BridgeCall& call) { 
                    call.requestTTS(prompt.c_str());
                    return true;
                 },
                // Predicate
                [&msg, forRadio](const BridgeCall& c) { 
                    return c.isActive() && 
                        // Make sure this is a normal conference node (not a parrot)
                        c.isNormal() && !c.isBackdoor() &&
                        // Make sure this is a call that has been involved in
                        // recent command activity.
                        (c.isRecentCommander() || (forRadio && c._isRadio())) &&
                        // Make sure this is NOT the call we just setup above
                        !(c._lineId == msg.getSourceBusId() && c._callId == msg.getSourceCallId());
                }
            );

            // Provide a status message announcing success.
            char msg[64];
            snprintf(msg, 64, "Node %s connected", payload.remoteNumber);
            _statusMessageText = msg;
            _statusMessageUpdateMs = _clock.timeMs();
            _statusMessageLevel = 0;
        }
    }
    else if (msg.isSignal(Message::SignalType::CALL_END)) {

        _lastCallListChangeMs = _clock.timeMs();

        PayloadCallEnd payload;
        assert(msg.size() == sizeof(payload));
        memcpy(&payload, msg.body(), sizeof(payload));

        _log.info("Call ended %u:%u (%s)", msg.getSourceBusId(), msg.getSourceCallId(),
            payload.remoteNumber);

        // (a back door call or a trunk isn't told to the radio, nor one that never was up)
        bool forRadio = false;
        if (_radioSpeech.on && _radioSpeech.all && msg.getSourceBusId() == _networkDestLineId)
            for (unsigned i = 0; i < _calls.size(); i++)
                if (_calls[i].isActive() && _calls[i].belongsTo(msg))
                    forRadio = !_calls[i].isBackdoor() && !_calls[i].isTrunk();

        _calls.visitIf(
            // Visitor
            RESET_VISITOR,
            // Predicate
            [&msg](const BridgeCall& c) { return c.belongsTo(msg); }         
        );

        // Announce the dropped connection to all of the *other* active calls
        // (if announcements are on)
        if (forRadio)
            _farDrop();
        string prompt = sayNode(payload.remoteNumber, "Node ");
        prompt += " disconnected.";
        
        if (_linkAnnouncements) _calls.visitIf(
            // Visitor
            [&prompt](BridgeCall& call) { 
                call.requestTTS(prompt.c_str()); 
                return true;
            },
            // Predicate
            [&msg, forRadio](const BridgeCall& c) { 
                return c.isActive() && 
                    // Make sure this is a normal conference node (not parrot)
                    c.isNormal() && !c.isBackdoor() &&
                    // Make sure this is a call that has been involved in
                    // recent command activity.
                    (c.isRecentCommander() || (forRadio && c._isRadio())) &&
                    // Make sure this is NOT the call we just dropped above
                    !(c._lineId == msg.getSourceBusId() && c._callId == msg.getSourceCallId());
            }
        );
    }
    else if ((msg.getType() == Message::Type::TTS_AUDIO || msg.getType() == Message::Type::TTS_END) &&
        msg.getDestCallId() == SAY_ALL_CALL_ID)
        _sayAllSpeech(msg);
    // Everything else gets passed directly to the call.
    else {
        _calls.visitIf(
            // Visitor
            [&msg](BridgeCall& call) { 
                call.consume(msg);
                // Stop on first find
                return false;
            },
            // Predicate
            [&msg](const BridgeCall& s) { return s.belongsTo(msg); }
        );
    }
}

/**
 * This function is the heart of the conference bridge. On every audio tick we 
 * do the following:
 * 
 * 1. Ask each active (speaking) conference participant to prepare input audio 
 *    frame to contribute to the final mix.
 * 2. Prepare a mixed audio frame for each conference participant. This is 
 *    customized because not all participants will want to hear their own audio
 *    in the mix.
 * 3. Give each participant an output audio frame.
 * 4. Clear the contributors' audio so its not used the next time.
 *
 * PERFORMANCE CRITICAL AREA!
 */
void Bridge::audioRateTick(uint32_t tickMs) {

    uint64_t startUs = _clock.timeUs();

    // Commands from other threads (the control socket, AMI)
    if (_actions)
        _actions->runPending();
    if (!_pendingGreetings.empty())
        _greetingsTick();
    _sayAllTick();
    
    // Tick each call so that we have an input frame for each.
    _visitActiveCalls(
        [tickMs](BridgeCall& call) { 
            // Tick the call to get it to produce an audio frame
            call.audioRateTick(tickMs);
            return true;
        }
    );

    if (_radioSpeech.on)
        for (unsigned i = 0; i < _calls.size(); i++)
            if (_calls[i].isActive() && _calls[i].isNormal() && _calls[i].hasInputAudio() && 
                _calls[i].getChannel() == 0)
                _talkMs = _clock.timeMs();

    if (_stats) {
        _visitActiveCalls([this](BridgeCall& call) { call.statsTick(*_stats); return true; });
        _publishStatus();
    }

    // Sound files being played to the main channel. Held files wait while
    // anyone in the main channel is transmitting.
    _playbackSet = false;
    if (_playback) {
        bool busy = false;
        for (unsigned i = 0; i < _calls.size() && !busy; i++)
            busy = _calls[i].isActive() && _calls[i].hasInputAudio() && _calls[i].getChannel() == 0;
        _playbackSet = _playback->tick(busy, _playbackFrame);
    }

    // Perform mixing and create a mixed output for each active call
    for (unsigned i = 0; i < _calls.size(); i++) {
       
        if (!_calls[i].isActive())
            continue;
        // The listen channel is mixed separately below (it needs this 
        // tick's output from the parrot calls)
        if (_calls[i].isListen())
            continue;

        // Figure out how many calls we are mixing. Keep in mind that calls only contribute
        // audio to themselves if echo mode is enabled for that call.
        int mixCount = 0;
        // Someone is transmitting, but it's a pause (nothing but zeros): keeps
        // this call keyed, with nothing to mix
        bool pause = false;
        const bool radio = _calls[i].isRadio();
        _talkers.clear();
        for (unsigned j = 0; j < _calls.size(); j++) {
            // Ignore calls that are inactive or are silent
            if (!_calls[j].isActive())
                continue;
            if (!_calls[j].hasInputAudio())
                continue;
            // Only the calls in the same channel hear each other
            if (_calls[j].getChannel() != _calls[i].getChannel())
                continue;
            // Ignore ourself if echo is turned off
            if (i == j && !_calls[j].isEcho())
                continue;
            if (radio)
                _talkers.push_back(&_calls[j]);
            if (_calls[j].isInputSilent()) {
                pause = true;
                continue;
            }
            mixCount++;
        }
        if (radio)
            _calls[i].setTalkers(_talkers);
        // A monitor link hears nothing from us
        if (_calls[i].isMonitor()) {
            int16_t silent[BLOCK_SIZE_48K] = { 0 };
            _calls[i].setConferenceOutput(silent, BLOCK_SIZE_48K, tickMs, 0);
            continue;
        }

        // The playback is one more voice in the main channel
        const bool hearsPlayback = _playbackSet && _calls[i].isNormal() && 
            _calls[i].getChannel() == 0;
        if (hearsPlayback)
            mixCount++;

        // This is the target for the mixing of the conference audio
        int16_t mixedFrame[BLOCK_SIZE_48K] = { 0 };

        if (hearsPlayback) {
            const int32_t scale = 0x7fff / mixCount;
            for (unsigned k = 0; k < BLOCK_SIZE_48K; k++)
                mixedFrame[k] += (int16_t)(((int32_t)_playbackFrame[k] * scale) >> 15);
        }

        // Now do the actual mixing
        if (mixCount > 0) {
            for (unsigned j = 0; j < _calls.size(); j++) {
                // Ignore calls that are inactive or are silent
                if (!_calls[j].isActive())
                    continue;
                // Ignore calls that have nothing to contribute
                if (!_calls[j].hasInputAudio() || _calls[j].isInputSilent())
                    continue;
                if (_calls[j].getChannel() != _calls[i].getChannel())
                    continue;
                // Default to scale of 1.0 in q11 format
                int16_t echoScale_q11 = 2048;
                // Look for the echo case.
                if (i == j) {
                    // Ignore calls that have echo turned off
                    if (!_calls[i].isEcho())
                        continue;
                    echoScale_q11 = _calls[i].getEchoScale();
                }
                // Mix call j's input into call i's output.
                // NOTE: This appears to be the most time-critical step in this 
                // process at the moment!
                _calls[j].extractInputAudio(mixedFrame, BLOCK_SIZE_48K, mixCount, tickMs, echoScale_q11);
            }
        }

        // Output call i's final/total result
        _calls[i].setConferenceOutput(mixedFrame, BLOCK_SIZE_48K, tickMs, 
            mixCount > 0 ? mixCount : (pause ? 1 : 0));
    }

    if (_parrotListenEnabled)
        _mixListenChannel(tickMs);

    if (!_taps.empty())
        _runTap();

    // Clear all contributions for this tick
    _visitActiveCalls([](BridgeCall& call) { call.clearInputAudio(); return true; });
    
    uint64_t endUs = _clock.timeUs();
    uint64_t durUs = endUs - startUs;
    if (durUs > _maxTickUs) {
        _maxTickUs = durUs;
        if (_maxTickUs > 5000)
            _log.info("Slowest bridge cycle: %ld us", _maxTickUs);
    }
}

// How long the parrot audio stays ducked after a listener stops talking
#define LISTEN_DUCK_HOLD_MS (500)
// Frames to come back up from fully ducked (so it doesn't pump)
#define LISTEN_DUCK_RELEASE_FRAMES (15)

static int16_t saturate16(int32_t v) {
    return (int16_t)std::max((int32_t)-32768, std::min((int32_t)32767, v));
}

void Bridge::_mixListenChannel(uint32_t tickMs) {

    // A caller that is still hearing the listen channel's prompt hears only that
    for (unsigned i = 0; i < _calls.size(); i++) {
        if (_calls[i].isActive() && _calls[i].isListen() && !_calls[i].isListenJoined()) {
            int16_t silent[BLOCK_SIZE_48K] = { 0 };
            _calls[i].setConferenceOutput(silent, BLOCK_SIZE_48K, tickMs, 0);
        }
    }

    bool anyListeners = false;
    bool anyTalking = false;
    for (unsigned i = 0; i < _calls.size(); i++) {
        if (_calls[i].isActive() && _calls[i].isListenJoined()) {
            anyListeners = true;
            if (_calls[i].hasListenInput())
                anyTalking = true;
        }
    }
    if (!anyListeners)
        return;

    // Ducking: drop right away when a listener talks, hold briefly after, 
    // and then come back up over a few frames.
    const uint64_t nowMs = _clock.timeMs();
    if (anyTalking)
        _lastListenTalkMs = nowMs;
    const bool ducked = _lastListenTalkMs != 0 && 
        nowMs - _lastListenTalkMs < LISTEN_DUCK_HOLD_MS;
    const float startGain = _parrotListenGain;
    float endGain;
    if (ducked)
        endGain = _parrotListenDuckGain;
    else
        endGain = std::min(1.0f, _parrotListenGain + 
            (1.0f - _parrotListenDuckGain) / LISTEN_DUCK_RELEASE_FRAMES);
    _parrotListenGain = endGain;

    // Everything from the parrot sessions: what each sends its caller and 
    // each caller's live audio. Scaled by the number of sources (like the
    // conference) so that it stays in range.
    int32_t parrotAcc[BLOCK_SIZE_48K] = { 0 };
    unsigned parrotSources = 0;
    for (unsigned j = 0; j < _calls.size(); j++) {
        const BridgeCall& c = _calls[j];
        // (the real time echo: what it sends back is all there is)
        if (!c.isActive() || !(c.isParrot() || c.isEchoMode()))
            continue;
        // A new caller isn't heard here until the parrot has greeted them
        // (and the network test), nor while it says goodbye
        if (!_parrotStreamGreetings && c.isParrotGreetingOrGoodbye())
            continue;
        if (c._lastOutputSet) {
            for (unsigned k = 0; k < BLOCK_SIZE_48K; k++)
                parrotAcc[k] += c._lastOutput[k];
            parrotSources++;
        }
        if (c._parrotLiveInSet) {
            for (unsigned k = 0; k < BLOCK_SIZE_48K; k++)
                parrotAcc[k] += c._parrotLiveIn[k];
            parrotSources++;
        }
    }
    int16_t parrotMix[BLOCK_SIZE_48K];
    if (parrotSources > 0) {
        // The gain ramps across the frame to avoid clicks
        for (unsigned k = 0; k < BLOCK_SIZE_48K; k++) {
            const float g = startGain + (endGain - startGain) * (float)k / BLOCK_SIZE_48K;
            parrotMix[k] = saturate16((int32_t)(g * (float)parrotAcc[k] / (float)parrotSources));
        }
    }

    // Each listener hears the (ducked) parrot mix plus the other listeners.
    // The talkers are added on top of the parrot mix rather than averaged
    // with it, so that the parrot audio drops by exactly the duck amount.
    for (unsigned i = 0; i < _calls.size(); i++) {
        if (!_calls[i].isActive() || !_calls[i].isListenJoined())
            continue;
        unsigned talkers = 0;
        for (unsigned j = 0; j < _calls.size(); j++)
            if (j != i && _calls[j].isActive() && _calls[j].hasListenInput())
                talkers++;
        const unsigned mixCount = (parrotSources > 0 ? 1 : 0) + talkers;
        int16_t mixedFrame[BLOCK_SIZE_48K] = { 0 };
        if (mixCount > 0) {
            int32_t acc[BLOCK_SIZE_48K] = { 0 };
            for (unsigned j = 0; j < _calls.size(); j++) {
                if (j == i || !_calls[j].isActive() || !_calls[j].hasListenInput())
                    continue;
                for (unsigned k = 0; k < BLOCK_SIZE_48K; k++)
                    acc[k] += _calls[j]._stageIn[k];
            }
            for (unsigned k = 0; k < BLOCK_SIZE_48K; k++) {
                // Several talkers at once share the range
                int32_t v = talkers > 1 ? acc[k] / (int32_t)talkers : acc[k];
                if (parrotSources > 0)
                    v += parrotMix[k];
                mixedFrame[k] = saturate16(v);
            }
        }
        _calls[i].setConferenceOutput(mixedFrame, BLOCK_SIZE_48K, tickMs, mixCount);
    }
}

/**
 * Publishes what the node is doing right now for the local status commands.
 * Only touches the shared state when something changed.
 */
void Bridge::_publishStatus() {
    StatsCounters::NodeStatus s;
    s.parrotMode = (_defaultMode == BridgeCall::Mode::PARROT);
    s.timeoutTimer = s.parrotMode && _parrotSessionLimitMs != 0;
    for (unsigned i = 0; i < _calls.size(); i++) {
        const BridgeCall& c = _calls[i];
        if (!c.isActive())
            continue;
        if (c.isTransmitting())
            s.rxKeyed = true;
        if (c.isOutputActiveRecently())
            s.txKeyed = true;
        if (!c.isPermanent()) {
            StatsCounters::Link l;
            l.name = c.getRemoteNodeNumber();
            l.mode = c.isMonitor() ? 'R' : 'T';
            l.keyed = c.isTransmitting();
            l.ip = c.getPeerIp();
            l.port = c.getPeerPort();
            l.outbound = c.isOriginated();
            l.connectedAt = c.getConnectedAt();
            l.keyAt = c.getKeyAt();
            l.unkeyAt = c.getUnkeyAt();
            l.channel = c.getChannel();
            l.app = c.isAppClient();
            l.permanent = _isPermanentLink(l.name);
            l.hideKeyed = std::find(_hideKeyed.begin(), _hideKeyed.end(), l.name) != _hideKeyed.end();
            l.talker = c.getInputTalkerId();
            l.trunk = c.isTrunk();
            l.trunkChannel = c.getTrunkChannel();
            l.timedOut = c.isRxMuted();
            l.broadcastMuted = c.isBroadcastMuted();
            l.dtmfMuted = c.isTransmitting() && c.isDtmfMuted();
            l.noiseMuted = c._noiseDropping || (c.isTransmitting() && c.isNoiseMuted());
            l.bridging = c._bridgeNodes;
            l.report = c.getLinkReportOthers();
            s.links.push_back(l);
        }
    }
    if (_maxChannel > 0)
        s.channels = _channelRoster();
    // Links that were dialed and aren't up yet
    for (const auto& p : _pending) {
        bool up = false;
        for (const auto& l : s.links)
            up |= (l.name == p.node);
        if (up)
            continue;
        StatsCounters::Link l;
        l.name = p.node;
        l.mode = 'C';
        l.outbound = true;
        l.connectedAt = p.since;
        l.permanent = _isPermanentLink(p.node);
        s.links.push_back(l);
    }
    if (!_lastStatusSet || !(s == _lastStatus)) {
        _stats->setNodeStatus(s);
        _lastStatus = s;
        _lastStatusSet = true;
    }
}

/**
 * Hands the tap this tick's audio. This has to happen after the mixing, since
 * the parrot output is only known then, and before the audio is cleared.
 */
void Bridge::_runTap() {
    BridgeTapSource sources[64];
    unsigned n = 0;
    for (unsigned i = 0; i < _calls.size() && n < 64; i++) {
        const BridgeCall& c = _calls[i];
        if (!c.isActive())
            continue;
        // The listen channel: only what the listeners say, when that's wanted
        // (what they hear is the parrot sessions, which are streamed already)
        if (c.isListen()) {
            if (!_parrotListenStream)
                continue;
            BridgeTapSource& s = sources[n++];
            s.id = i;
            s.name = c._remoteNodeNumber.c_str();
            s.a = c.isListenJoined() && c._stageInSet && !c._stageInSilent ? c._stageIn : nullptr;
            s.b = nullptr;
            continue;
        }
        // What is said in a channel of its own isn't streamed
        if (c.isNormal() && c.getChannel() != 0)
            continue;
        BridgeTapSource& s = sources[n++];
        s.id = i;
        s.name = c._remoteNodeNumber.c_str();
        // (0: not known, ex: a local link)
        s.rate = codecSampleRate(c._bridgeIn.getCodec());
        if (s.rate == 0)
            s.rate = 48000;
        s.keyed = c.isTransmitting();
        if (c.isNormal()) {
            // (a call muted for an RX timeout isn't streamed either)
            s.a = c._stageInSet && !c._stageInSilent && !c._rxMuted && !c._bcMuted && !c._noiseDropping ? c._stageIn : nullptr;
            s.b = nullptr;
        } else {
            // Parrot (and tone/program) sessions: what the caller hears 
            // from us, and what they are saying. The parrot's greeting and
            // goodbye aren't streamed unless that's wanted, nor what the
            // caller says meanwhile.
            const bool quiet = !_parrotStreamGreetings && c.isParrotGreetingOrGoodbye();
            s.a = c._lastOutputSet && !quiet ? c._lastOutput : nullptr;
            s.b = c._parrotLiveInSet && !quiet ? c._parrotLiveIn : nullptr;
        }
    }
    if (_playbackSet && n < 64) {
        BridgeTapSource& s = sources[n++];
        s.id = PLAYBACK_TAP_ID;
        s.a = _playbackFrame;
        s.b = nullptr;
        s.name = nullptr;
    }
    for (BridgeTap* t : _taps)
        t->tapAudio(sources, n);
}

void Bridge::oneSecTick() {

    // The squelch trims can be edited in their file while the program runs
    if (_squelchTrim) {
        std::string err;
        if (_squelchTrim->reloadIfChanged(err))
            _log.info("Squelch trim read again from its file (%u node(s))", 
                (unsigned)_squelchTrim->all().size());
        else if (!err.empty())
            _log.error("Squelch trim file not used, the trims stay as they were: %s", err.c_str());
    }
    if (_denoise) {
        std::string err;
        if (_denoise->reloadIfChanged(err))
            _log.info("Noise reduction read again from its file (%u node(s))", 
                (unsigned)_denoise->all().size());
        else if (!err.empty())
            _log.error("Noise reduction file not used, the nodes stay as they were: %s", err.c_str());
    }
    if (_emphasis) {
        std::string err;
        if (_emphasis->reloadIfChanged(err))
            _log.info("Emphasis read again from its file (%u node(s))", 
                (unsigned)_emphasis->all().size());
        else if (!err.empty())
            _log.error("Emphasis file not used, the nodes stay as they were: %s", err.c_str());
    }

    if (_stats) {
        time_t now = time(nullptr);
        struct tm t;
        localtime_r(&now, &t);
        _stats->rollDay((t.tm_year + 1900) * 1000 + t.tm_yday + 1);
    }


    // (the talker is settled first: the calls' ticks send it on)
    // If there are any calls with recent talking activity then move that 
    // talker ID to all active calls in the same channel (a talker in one channel 
    // isn't shown in another).
    for (unsigned channel = 0; channel <= (_maxChannel > 0 ? _maxChannel : 0); channel++) {

        bool foundTalker = false;
        string talkerId;

        // (a call that is keyed now first, then one that was a moment ago)
        for (unsigned pass = 0; pass < 2 && !foundTalker; pass++)
        _calls.visitIf(
            // Visitor
            [&foundTalker, &talkerId](const BridgeCall& call) { 
                foundTalker = true;
                talkerId = call.getInputTalkerId();
                // (none given: the node, or an app user's call sign; a USRP
                // partner shows it)
                if (talkerId.empty())
                    talkerId = call.getRemoteNodeNumber();
                return false;
            },
            // Predicate
            [channel, pass](const BridgeCall& c) { 
                return c.isActive() && c.isNormal() && c.getChannel() == channel && 
                    c.isInputActiveRecently() && !c._bcMuted && !c.isDtmfMuted() && !c.isNoiseMuted() && (pass == 1 || c.isTransmitting()); 
            }
        );

        // Assuming there is an active talker, assert it on all calls. Note
        // that the talker may be blank if the active call has not been 
        // provided with a talker ID.
        if (foundTalker) {
            _calls.visitIf(
                [&talkerId](BridgeCall& call) { 
                    call.setOutputTalkerId(talkerId.c_str());
                    return true;
                },
                [channel](const BridgeCall& s) { 
                    return s.isActive() && s.isNormal() && s.getChannel() == channel; 
                }
            );
        }
    }

    // Tick each call
    _visitActiveCalls(
        [](BridgeCall& call) { 
            call.oneSecTick();
            return true;
        }
    );

    _channelsOneSecTick();
    _broadcastTick();
    _rxTimeoutTick();
    _noiseCheckTick();
    _bridgeCheckTick();
    _loopCheckTick();
    _farNodesTick();
    _linksOneSecTick();
    _trunksOneSecTick();
}

// ----- Channels ---------------------------------------------------------------

void Bridge::setChannels(unsigned maxChannel, unsigned idleSec) {
    _maxChannel = std::min(maxChannel, (unsigned)MAX_CHANNELS);
    _channelIdleMs = idleSec * 1000;
    if (_maxChannel > 0)
        _log.info("Channels 1 to %u (*0N to go to one, *00 to get back), idle %u s", 
            _maxChannel, idleSec);
}

unsigned Bridge::_othersInChannel(const BridgeCall& call) const {
    unsigned n = 0;
    for (unsigned i = 0; i < _calls.size(); i++) {
        const BridgeCall& c = _calls[i];
        // (trunk calls to other hubs aren't nodes; who is on the other hubs is
        // counted from what they say)
        if (&c != &call && c.isActive() && c.isNormal() && !c.isTrunk() && 
            c.getChannel() == call.getChannel())
            n++;
    }
    return n;
}

std::string Bridge::_hereText(const BridgeCall& call) const {
    const unsigned here = _othersInChannel(call);
    const unsigned there = _remoteInChannel(call.getChannel());
    const unsigned n = here + there;
    std::string s;
    if (n == 0)
        return "You are the only node here.";
    s = n == 1 ? "There is 1 other node here" : "There are " + std::to_string(n) + " other nodes here";
    if (there > 0)
        s += here == 0 ? (n == 1 ? ", on another hub" : ", on other hubs") :
            ", " + std::to_string(there) + " of them on other hubs";
    return s + ".";
}

/**
 * Called when a call asks (DTMF) to go to a channel.
 */
void Bridge::_moveToChannel(BridgeCall& call, unsigned channel) {

    if (call.isTrunk())
        return;
    if (_maxChannel == 0) {
        call.requestTTS("Channels are not turned on.");
        return;
    }
    if (channel > _maxChannel) {
        call.requestTTS(("Channel " + std::to_string(channel) + " is not available. The channels are 1 to " + 
            std::to_string(_maxChannel) + ".").c_str());
        return;
    }
    const std::string name = channel == 0 ? "the main channel" : "channel " + std::to_string(channel);
    if (call._channel == channel) {
        call.requestTTS(("You are already in " + name + ". " + _hereText(call)).c_str());
        return;
    }
    _log.info("Call %u/%d (%s) moves from channel %u to %u", call._lineId, call._callId, 
        call._remoteNodeNumber.c_str(), call._channel, channel);
    call._channel = channel;
    // The idle time is counted from now
    _channelActiveMs[channel] = _clock.timeMs();
    // (the call is in the channel now, so the others here are the others of the channel)
    call.requestTTS(("You are now in " + name + ". " + _hereText(call)).c_str());
}

/**
 * A channel that nobody has talked in for a while sends everyone in it back to
 * the main channel.
 */
void Bridge::_channelsOneSecTick() {
    if (_maxChannel == 0 || _channelIdleMs == 0)
        return;
    const uint64_t now = _clock.timeMs();
    for (unsigned channel = 1; channel <= _maxChannel; channel++) {
        // Talking on other hubs comes in on their channel calls, so "quiet"
        // means quiet on every hub
        bool any = false, active = false;
        for (unsigned i = 0; i < _calls.size(); i++) {
            const BridgeCall& c = _calls[i];
            if (c.isActive() && c.isNormal() && c.getChannel() == channel) {
                if (!c.isTrunk())
                    any = true;
                if (c.isInputActiveRecently())
                    active = true;
            }
        }
        if (!any)
            continue;
        if (active) {
            _channelActiveMs[channel] = now;
            continue;
        }
        if (now - _channelActiveMs[channel] < _channelIdleMs)
            continue;
        _log.info("Channel %u is idle, sending its calls back to the main channel", channel);
        // Everyone goes first, and then each is told who is in the main channel
        std::vector<unsigned> returned;
        for (unsigned i = 0; i < _calls.size(); i++) {
            if (_calls[i].isActive() && _calls[i].isNormal() && !_calls[i].isTrunk() && 
                _calls[i].getChannel() == channel) {
                _calls[i]._channel = 0;
                returned.push_back(i);
            }
        }
        for (unsigned i : returned)
            _calls[i].requestTTS(("Channel " + std::to_string(channel) + 
                " has been idle. You are now back in the main channel. " + 
                _hereText(_calls[i])).c_str());
    }
}

bool Bridge::isWithOthers(unsigned lineId, unsigned callId) const {
    for (unsigned i = 0; i < _calls.size(); i++) {
        const BridgeCall& c = _calls[i];
        if (c.isActive() && c._lineId == lineId && c._callId == callId)
            return c.isNormal() || c.isListen() || 
                (_parrotConference && c._mode != BridgeCall::Mode::PROGRAM);
    }
    return false;
}

void Bridge::tenSecTick() {

    // #### TODO: REVIEW getConnectedNodes() and eliminate some redundancy

    // The nodes that we are connected to directly (a hub's channel calls 
    // aren't more nodes).
    //
    // Only the direct links go to the stats server: each node reports its own
    // links, so a node's stats page shows the nodes that it is connected to 
    // directly (the links lists that go to the other nodes still have the
    // whole network, see LineIAX2::Call::tenSecTick()).
    LinkListBuilder connectList({ _nodeNumber });

    _visitActiveCalls(
        [&connectList](BridgeCall& call) { 

            // Pass the tick down
            call.tenSecTick();

            if (!call.isPermanent() && !call.isTrunkChannel())
                connectList.add(call.isMonitor() ? 'R' : 'T', call.getRemoteNodeNumber());

            return true;
        }
    );

    // The stats thread reads the node list directly. An empty list is 
    // reported too so that nodes that have left go away.
    if (_stats)
        _stats->setNodeList(connectList.str());

    // (Not when the list is too long for a MessageCarrier, which is what a queue
    // to another thread holds: a few hundred calls. The stats read _stats.)
    const string linkReport = connectList.str();
    if (!connectList.items().empty() && linkReport.length() + 1 <= MessageCarrier::capacity()) {

        // Make a message that will be picked up by something that can forward it 
        // on to the stats server.
        MessageWrapper msg(Message::Type::SIGNAL, Message::SignalType::LINK_REPORT,
            // Include the null termination
            linkReport.length() + 1, (const uint8_t*)linkReport.c_str(), 
            0, 0);
        msg.setSource(_lineId, Message::UNKNOWN_CALL_ID);
        msg.setDest(_statsLineId, Message::UNKNOWN_CALL_ID);
        _bus.consume(msg);
    }
}

void Bridge::_visitActiveCalls(std::function<bool(BridgeCall&)> cb) {
    _calls.visitIf(cb, ACTIVE_PRED);
}

void Bridge::_visitActiveCalls(std::function<bool(const BridgeCall&)> cb) const {
    _calls.visitIf(cb, ACTIVE_PRED);
}

// ----- App greetings in words ----------------------------------------------

string Bridge::fillAppGreeting(const string& text, unsigned links, const string& node,
    const string& callsign, unsigned allLinks) {
    string out;
    for (size_t i = 0; i < text.size(); ) {
        if (text[i] == '$') {
            if (text.compare(i, 6, "$links") == 0) { out += to_string(links); i += 6; continue; }
            if (text.compare(i, 7, "$alinks") == 0) { out += to_string(allLinks); i += 7; continue; }
            if (text.compare(i, 5, "$node") == 0) { out += addSpaces(node.c_str()); i += 5; continue; }
            if (text.compare(i, 9, "$callsign") == 0) { out += callsign; i += 9; continue; }
        }
        out += text[i++];
    }
    return out;
}

unsigned Bridge::stations() const {
    unsigned n = 0;
    for (unsigned i = 0; i < _calls.size(); i++) {
        const BridgeCall& c = _calls[i];
        // (channel calls between hubs aren't connections of their own)
        if (c.isActive() && !c.isPermanent() && !c.isTrunkChannel() &&
            std::find(_ownNodes.begin(), _ownNodes.end(), c.getRemoteNodeNumber()) == _ownNodes.end())
            n++;
    }
    return n;
}

unsigned Bridge::_connectionCount() const {
    // Those here, and those on this program's own nodes that are linked here
    unsigned n = stations();
    if (_ownNodeStations)
        for (unsigned i = 0; i < _calls.size(); i++) {
            const BridgeCall& c = _calls[i];
            if (c.isActive() && !c.isPermanent() &&
                std::find(_ownNodes.begin(), _ownNodes.end(), c.getRemoteNodeNumber()) != _ownNodes.end())
                n += _ownNodeStations(c.getRemoteNodeNumber());
        }
    return n;
}

unsigned Bridge::_allConnectionCount() const {
    // The nodes behind the links, each once: not this node, not this program's
    // own nodes (their stations are in _connectionCount()), not one that is
    // linked here directly (it's counted already)
    vector<string> exclude = _ownNodes;
    exclude.push_back(_nodeNumber);
    LinkListBuilder all(exclude);
    size_t direct = 0;
    for (unsigned pass = 0; pass < 2; pass++) {
        for (unsigned i = 0; i < _calls.size(); i++) {
            const BridgeCall& c = _calls[i];
            if (!c.isActive() || c.isPermanent() || c.isTrunkChannel() ||
                std::find(_ownNodes.begin(), _ownNodes.end(), c.getRemoteNodeNumber()) != _ownNodes.end())
                continue;
            if (pass == 0)
                all.add('T', c.getRemoteNodeNumber());
            else
                all.addBehind('T', c.getLinkReportOthers());
        }
        if (pass == 0)
            direct = all.items().size();
    }
    return _connectionCount() + (unsigned)(all.items().size() - direct);
}

void Bridge::_greetingsTick() {
    const uint64_t now = _clock.timeMs();
    for (auto it = _pendingGreetings.begin(); it != _pendingGreetings.end(); ) {
        if (now < it->dueMs) {
            ++it;
            continue;
        }
        for (unsigned i = 0; i < _calls.size(); i++) {
            BridgeCall& c = _calls[i];
            if (c.isActive() && c._lineId == it->lineId && (unsigned)c._callId == it->callId) {
                const unsigned links = _connectionCount();
                // Alone: the words for that, if there are some
                const string& words = (links <= 1 && !_appGreetingTextAlone.empty()) ?
                    _appGreetingTextAlone : _appGreetingText;
                if (!words.empty()) {
                    const string text = fillAppGreeting(words, links, _nodeNumber, c.getRemoteNodeNumber(),
                        words.find("$alinks") != string::npos ? _allConnectionCount() : links);
                    _log.info("App greeting to %s: %s", c.getRemoteNodeNumber().c_str(), text.c_str());
                    c.requestTTS(text.c_str());
                }
                break;
            }
        }
        it = _pendingGreetings.erase(it);
    }
}

    }
}
