/**
 * Copyright (C) 2026, Ampersand project contributors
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
 *
 * Opens several calls to a node and holds each one up with its own steady 
 * tone, to give the Icecast streams something to carry. Calls come up one
 * after the other (so the connection order is known), and then all talk 
 * together for a while. It doesn't judge anything: scripts/e2e/stream-check.py
 * looks at what arrived at the Icecast server.
 *
 * Usage: stream-callers-test <host:port/node> <holdSec> <hz,hz,...> [amplitude]
 *
 * holdSec is how long all of the calls are up together. amplitude is a 
 * fraction of full scale for each tone (default 0.2).
 *
 * For checking the stats that a node reports, these environment variables 
 * change what the calls do:
 *   STREAM_CALLERS_TALK_SEC=n   Instead of talking from the moment each call is up,
 *                               all calls talk for exactly n seconds (may be a 
 *                               fraction), starting 2 seconds after all are up.
 *   STREAM_CALLERS_DTMF=digits  The first call presses these keys, 1 second after 
 *                               all are up.
 *   STREAM_CALLERS_FIRST=n      The first call's node number (default 1001; the others follow).
 *   STREAM_CALLERS_PRINT_LINKS=1  Print "LINKS <call> <list>" when the list of links a
 *                               call is told (app_rpt's "L") changes.
 *   STREAM_CALLERS_PRINT_TEXT=1  Print "TEXT <call> T <text>" when a call is told about a
 *                               link that came up or went away (app_rpt's "T").
 *   STREAM_CALLERS_PORT_BASE=n  First local UDP port (default 4620). Use a different one for
 *                               each run against the same node while earlier calls are still up.
 *   STREAM_CALLERS_PL=hz        Every call also sends this CTCSS (PL) tone under its audio.
 *   STREAM_CALLERS_DCS=code     Every call also sends this DCS code (octal digits, add "i"
 *                               to invert, ex: 023 or 023i) under its audio.
 *   STREAM_CALLERS_SUB_DB=db    Level of the PL tone / DCS signal (default -25).
 *   STREAM_CALLERS_WAIT_GREETING=1  Wait for the parrot to finish its greeting (audio 
 *                               followed by 5 s of quiet) before talking. Talking
 *                               starts 2 s after that instead of 2 s after all are up.
 *   STREAM_CALLERS_RX_TIMELINE=1  After the first call's talking is over (needs
 *                               STREAM_CALLERS_TALK_SEC), print what the node sends back as 
 *                               a line "TIMELINE: <kind>:<ms> ...": _ quiet, S speech
 *                               (anything that isn't the 500 Hz tone), T the caller's own 
 *                               tone being played back (call 1 must talk at 500 Hz), G a
 *                               gap with nothing sent (not keyed).
 *   STREAM_CALLERS_CODEC=name     The CODEC to ask for: ulaw, slin8, slin16 (default), g722,
 *                               slin48 or opus (the node has to have it turned on).
 *   STREAM_CALLERS_TALK_REPEAT=n  Talk n times (STREAM_CALLERS_TALK_SEC each, 3 s apart).
 *   STREAM_CALLERS_BURST_MS=n   The audio goes out in bursts every n ms (held back, then all of
 *                               it at once), like a connection with jitter: the far end's jitter
 *                               buffer has to hold more of it. A talk=off sends what is held and
 *                               then the unkey, as a node does.
 *   STREAM_CALLERS_SCRIPT="sec:call:action,..."  Things that happen at times (seconds after 
 *                               all calls are up) to calls (1, 2, 3...): talk=on, talk=off
 *                               and dtmf=<keys>. All calls talk (their own tone) from the 
 *                               start, unless a talk=off is at 0. Prints "RX <sec> <call>
 *                               <dB of each call's tone>..." lines for what each call 
 *                               hears, for each second (STREAM_CALLERS_RX_BUCKET_MS), when it's
 *                               done (then a last column: all of the audio). With
 *                               STREAM_CALLERS_RX_BY_STAMP=1 a frame goes in a bucket by
 *                               the sender's timestamp (lined up with the arrival of its
 *                               first frame), not by when it arrived, so that 20 ms buckets
 *                               hold a frame each however the frames arrive. Also freq=<hz>
 *                               changes the tone that a call sends, and links=<a>/<b>/... sends
 *                               "L a,b,..." (what an ASL node says it is linked to), and
 *                               text=<a>_<b>+<c> sends any text ("a b,c"), and
 *                               hangup ends the call. mute=on sends nothing but zeros
 *                               (still keyed) until mute=off, and talk=stop stops sending
 *                               without an unkey, as some apps do. dial=<digit> sends that
 *                               DTMF digit's two tones in the audio, in place of the call's 
 *                               own tone, until dial=off. noise=hash and noise=buzz (60 Hz)
 *                               send noise in place of it, until noise=off.
 *   STREAM_CALLERS_USER/_SECRET  Call as this user with this password (default: the
 *                               public user "radio").
 *   STREAM_CALLERS_SILENT=1     The calls never talk.
 *   STREAM_CALLERS_ALLOW_END=1  It isn't a failure if the node ends the calls
 *                               (ex: the parrot session limit).
 */
#include <sys/socket.h>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <iostream>
#include <vector>
#include <memory>
#include <string>
#include <sstream>
#include <deque>
#include <map>
#include <fstream>
#include <iterator>

#include "kc1fsz-tools/linux/StdClock.h"
#include "kc1fsz-tools/linux/MTLog.h"

#include "amp/Ampersand.h"
#include "NullLog.h"
#include "LineIAX2.h"
#include "EventLoop.h"
#include "BridgeOut.h"
#include "IAX2Util.h"
#include "Transcoder_SLIN_48K.h"
#include "SubAudibleDetector.h"
#include "Transcoder_SLIN_16K.h"
#include "Transcoder_G711_ULAW.h"
#include "Transcoder_G722.h"
#include "Transcoder_Opus.h"

using namespace std;
using namespace kc1fsz;

static const unsigned MAX_SIDES = 8;
static const unsigned LINE_ID_BASE = 1;
static const unsigned LINE_ID_TEST = 20;
static CODECType CODEC = CODECType::IAX2_CODEC_SLIN_16K;
static const unsigned STAGGER_MS = 1500;

static LineIAX2::Call callSpace[MAX_SIDES][2];

class Tester : public MessageConsumer, public Runnable2 {
public:

    Tester(Log& log, Clock& clock, const vector<double>& hz, double amp) 
    :   _log(log), _clock(clock), _hz(hz), _amp(amp), _n(hz.size()) { 
        if (getenv("STREAM_CALLERS_TALK_SEC"))
            _talkMs = (uint64_t)(atof(getenv("STREAM_CALLERS_TALK_SEC")) * 1000);
        _silent = getenv("STREAM_CALLERS_SILENT") != nullptr;
        if (getenv("STREAM_CALLERS_TALK_REPEAT"))
            _repeat = max(1, atoi(getenv("STREAM_CALLERS_TALK_REPEAT")));
        _waitGreeting = getenv("STREAM_CALLERS_WAIT_GREETING") != nullptr;
        _timeline = getenv("STREAM_CALLERS_RX_TIMELINE") != nullptr;
        for (unsigned i = 0; i < hz.size() && i < MAX_SIDES; i++)
            _toneHz[i] = hz[i];
        if (getenv("STREAM_CALLERS_BURST_MS"))
            _burstMs = atoi(getenv("STREAM_CALLERS_BURST_MS"));
        if (getenv("STREAM_CALLERS_RX_BUCKET_MS"))
            _rxBucketMs = max(20, atoi(getenv("STREAM_CALLERS_RX_BUCKET_MS")));
        _rxByStamp = getenv("STREAM_CALLERS_RX_BY_STAMP") != nullptr;
        if (getenv("STREAM_CALLERS_SCRIPT")) {
            _scriptMode = true;
            stringstream ss(getenv("STREAM_CALLERS_SCRIPT"));
            string item;
            while (getline(ss, item, ',')) {
                // sec:call:action
                const size_t a = item.find(':'), b = item.find(':', a + 1);
                if (a == string::npos || b == string::npos)
                    continue;
                ScriptEvent e;
                e.ms = (uint64_t)(atof(item.substr(0, a).c_str()) * 1000);
                e.call = atoi(item.substr(a + 1, b - a - 1).c_str()) - 1;
                e.action = item.substr(b + 1);
                _script.push_back(e);
            }
        }
        if (getenv("STREAM_CALLERS_PL"))
            _plHz = atof(getenv("STREAM_CALLERS_PL"));
        if (getenv("STREAM_CALLERS_DCS")) {
            string d = getenv("STREAM_CALLERS_DCS");
            _dcsInvert = !d.empty() && d.back() == 'i';
            _dcsCode = (unsigned)strtoul(d.c_str(), nullptr, 8);
        }
        if (getenv("STREAM_CALLERS_SUB_DB"))
            _subDb = atof(getenv("STREAM_CALLERS_SUB_DB"));
        if (getenv("STREAM_CALLERS_DTMF"))
            _dtmf = getenv("STREAM_CALLERS_DTMF");
    }

    void setLine(unsigned side, LineIAX2* l) { _s[side].line = l; }

    virtual void consume(const Message& msg) {
        const unsigned side = msg.getSourceBusId() - LINE_ID_BASE;
        if (side >= _n)
            return;
        Side& s = _s[side];
        if (msg.isSignal(Message::SignalType::CALL_START)) {
            PayloadCallStart p;
            memcpy(&p, msg.body(), std::min((unsigned)sizeof(p), msg.size()));
            s.callId = msg.getSourceCallId();
            s.up = true;
            s.out.init(&_log, &_clock);
            s.out.setCodec(p.codec);
            s.out.setSink([&s](const Message& m) { s.line->consume(m); });
            _log.info("Call %u up (%.0f Hz)", side + 1, _hz[side]);
        }
        else if (msg.getType() == Message::Type::AUDIO) {
            // What the node sends us (the parrot's greeting, for one)
            _lastRxMs = _clock.timeMs();
            if (_scriptMode)
                _analyzeRx(side, msg);
            if (_timeline && side == 0 && _talkStartMs != 0 && _lastRxMs > _talkStartMs + _talkMs &&
                msg.size() == 640)
                _classifyRx(msg);
        }
        else if (msg.isSignal(Message::SignalType::LINK_NEWS)) {
            if (getenv("STREAM_CALLERS_PRINT_TEXT")) {
                printf("TEXT %u T %s\n", side + 1, (const char*)msg.body());
                fflush(stdout);
            }
        }
        else if (msg.isSignal(Message::SignalType::LINK_REPORT)) {
            if (getenv("STREAM_CALLERS_PRINT_LINKS")) {
                const string list((const char*)msg.body(), msg.size());
                if (!s.linksSeen || list != s.lastLinks) {
                    s.linksSeen = true;
                    s.lastLinks = list;
                    printf("LINKS %u [%s]\n", side + 1, list.c_str());
                    fflush(stdout);
                }
            }
        }
        else if (msg.isSignal(Message::SignalType::CALL_END)) {
            if (s.up && !s.ended) {
                s.ended = true;
                _log.info("Call %u ended", side + 1);
            }
        }
    }

    // The main loop uses this to start the next call
    bool nextCallDue(unsigned& side) {
        if (_started >= _n)
            return false;
        if (_started > 0 && _clock.timeMs() < _lastStartMs + STAGGER_MS)
            return false;
        side = _started++;
        _lastStartMs = _clock.timeMs();
        return true;
    }

    virtual void audioRateTick(uint32_t tickMs) {
        if (allUp() && _allUpMs == 0) {
            _allUpMs = _clock.timeMs();
            _log.info("All calls up");
        }
        if (_scriptMode && _allUpMs != 0) {
            const uint64_t now = _clock.timeMs();
            for (ScriptEvent& e : _script) {
                if (e.done || now < _allUpMs + e.ms || e.call < 0 || (unsigned)e.call >= _n)
                    continue;
                e.done = true;
                if (e.action == "talk=on") _talkOn[e.call] = true;
                else if (e.action == "talk=off") {
                    // A node tells the far end when it unkeys, as well as stopping
                    // (after the audio that is still held back)
                    if (_talkOn[e.call] && _s[e.call].up) {
                        _flushHeld(e.call, true);
                        MessageEmpty u = MessageEmpty::signal(Message::SignalType::RADIO_UNKEY_GEN);
                        u.setSource(LINE_ID_TEST, 0);
                        u.setDest(LINE_ID_BASE + e.call, _s[e.call].callId);
                        _s[e.call].line->consume(u);
                    }
                    _talkOn[e.call] = false;
                }
                else if (e.action == "talk=stop") _talkOn[e.call] = false;
                else if (e.action == "mute=on") _muted[e.call] = true;
                else if (e.action == "mute=off") _muted[e.call] = false;
                else if (e.action.rfind("noise=", 0) == 0) 
                    _noise[e.call] = e.action == "noise=hash" ? 1 : e.action == "noise=buzz" ? 2 : 0;
                // A sound file while it talks (48 kHz, 16 bit, no header), once, instead of the tone
                else if (e.action.rfind("play=", 0) == 0) {
                    ifstream f(e.action.substr(5), ios::binary);
                    const string d((istreambuf_iterator<char>(f)), istreambuf_iterator<char>());
                    _play[e.call].assign((const int16_t*)d.data(), (const int16_t*)d.data() + d.size() / 2);
                    _playIx[e.call] = 0;
                    _playing[e.call] = true;
                }
                else if (e.action == "dial=off") _dial[e.call] = 0;
                else if (e.action.rfind("dial=", 0) == 0) _dial[e.call] = e.action[5];
                else if (e.action.rfind("freq=", 0) == 0) _toneHz[e.call] = atof(e.action.c_str() + 5);
                // What this call says it is linked to, as an ASL node does ("links=" alone: nothing)
                else if (e.action.rfind("links=", 0) == 0 && _s[e.call].up) {
                    string list = e.action.substr(6);
                    for (auto& c : list) if (c == '/') c = ',';
                    _s[e.call].line->sendText(_s[e.call].callId, ("L " + list).c_str());
                }
                // Any text, with _ for spaces
                else if (e.action.rfind("text=", 0) == 0 && _s[e.call].up) {
                    string text = e.action.substr(5);
                    for (auto& c : text) if (c == '_') c = ' '; else if (c == '+') c = ',';
                    _s[e.call].line->sendText(_s[e.call].callId, text.c_str());
                }
                else if (e.action.rfind("dtmf=", 0) == 0)
                    for (char c : e.action.substr(5))
                        _pendingKeys[e.call].push_back(c);
                // This call hangs up
                else if (e.action == "hangup" && _s[e.call].up) {
                    _talkOn[e.call] = false;
                    _s[e.call].line->dropCall(_s[e.call].callId);
                    _log.info("Call %d hung up", e.call + 1);
                }
            }
            // One key every 200 ms
            for (unsigned side = 0; side < _n; side++) {
                if (_pendingKeys[side].empty() || now < _nextKeyMs[side])
                    continue;
                PayloadDtmfGen p;
                p.symbol = _pendingKeys[side].front();
                _pendingKeys[side].pop_front();
                _nextKeyMs[side] = now + 200;
                MessageWrapper m(Message::Type::SIGNAL, Message::SignalType::DTMF_GEN,
                    sizeof(p), (const uint8_t*)&p, 0, 0);
                m.setSource(LINE_ID_TEST, 0);
                m.setDest(LINE_ID_BASE + side, _s[side].callId);
                _s[side].line->consume(m);
            }
            for (unsigned side = 0; side < _n; side++) {
                if (_talkOn[side])
                    _talk(side, tickMs);
                _flushHeld(side, false);
            }
            return;
        }
        // Key presses from the first call
        if (_allUpMs != 0 && _dtmfIx < _dtmf.length() && 
            _clock.timeMs() >= _allUpMs + 1000 + 200 * _dtmfIx) {
            PayloadDtmfGen p;
            p.symbol = _dtmf[_dtmfIx++];
            MessageWrapper m(Message::Type::SIGNAL, Message::SignalType::DTMF_GEN,
                sizeof(p), (const uint8_t*)&p, 0, 0);
            m.setSource(LINE_ID_TEST, 0);
            m.setDest(LINE_ID_BASE, _s[0].callId);
            _s[0].line->consume(m);
        }
        if (_silent)
            return;
        // In the timed mode everyone talks together in the window
        if (_talkMs != 0) {
            const uint64_t now = _clock.timeMs();
            if (_allUpMs == 0)
                return;
            if (_waitGreeting && _talkStartMs == 0) {
                // The greeting is over when the audio has stopped for 5 s (the parrot pauses
                // 3.5 s between the parts of it) (or 
                // we've waited 30 s)
                if ((_lastRxMs != 0 && now > _lastRxMs + 5000) || now > _allUpMs + 30000)
                    _talkStartMs = now + 500;
                return;
            }
            const uint64_t start = _waitGreeting ? _talkStartMs : _allUpMs + 2000;
            const uint64_t period = _talkMs + 3000;
            if (now < start || now >= start + _repeat * period || (now - start) % period >= _talkMs)
                return;
        }
        for (unsigned side = 0; side < _n; side++)
            _talk(side, tickMs);
    }

    bool allUp() const {
        for (unsigned i = 0; i < _n; i++)
            if (!_s[i].up)
                return false;
        return true;
    }
    bool isDone() const { return _allUpMs != 0 && _clock.timeMs() > _allUpMs + _holdMs; }
    bool anyEnded() const {
        for (unsigned i = 0; i < _n; i++)
            if (_s[i].ended)
                return true;
        return false;
    }
    void setHoldMs(unsigned ms) { _holdMs = ms; }

    void printRx() const {
        if (!_scriptMode)
            return;
        for (const auto& b : _rxPower) {
            // (the time that the bucket starts at, in ms after all the calls were up)
            cout << "RX " << b.first.first * _rxBucketMs << " " << b.first.second + 1;
            // (one column per tone, then all of the audio)
            for (unsigned f = 0; f <= _hz.size(); f++) {
                const double p = b.second[f] / max(1u, _rxCount.at(b.first));
                cout << " " << (p > 1e-12 ? 10 * log10(p) : -120.0);
            }
            cout << endl;
        }
    }

    void printTimeline() const {
        if (!_timeline)
            return;
        cout << "TIMELINE:";
        for (const auto& run : _runs)
            cout << " " << run.first << ":" << run.second;
        cout << endl;
    }
    unsigned size() const { return _n; }

private:

    struct Side {
        LineIAX2* line = nullptr;
        bool up = false, ended = false;
        unsigned callId = 0;
        bool linksSeen = false;
        std::string lastLinks;
        BridgeOut out;
        uint64_t sampleIx = 0;
        double dcsLp = 0;
        double phase = 0;
        // STREAM_CALLERS_BURST_MS: the audio not sent yet
        struct Held { vector<uint8_t> slin; uint32_t tickMs; };
        vector<Held> held;
        uint64_t heldSinceMs = 0;
        // What the node sends, decoded for the RX levels (the CODECs that keep state)
        Transcoder_G711_ULAW ulawDec;
        Transcoder_G722 g722Dec;
        Transcoder_Opus opusDec;
    };

    // How much of each of the calls' tones this call is hearing, by the second
    void _analyzeRx(unsigned side, const Message& msg) {
        if (_allUpMs == 0)
            return;
        // At the CODEC's own rate
        int16_t pcm[960];
        unsigned n = 0, rate = 0;
        Side& sd = _s[side];
        switch (msg.getFormat()) {
            case CODECType::IAX2_CODEC_SLIN_16K: {
                if (msg.size() != 640)
                    return;
                Transcoder_SLIN_16K dec;
                dec.decode(msg.body(), msg.size(), pcm, 320);
                n = 320; rate = 16000;
                break;
            }
            case CODECType::IAX2_CODEC_G711_ULAW:
                sd.ulawDec.decode(msg.body(), msg.size(), pcm, 160);
                n = 160; rate = 8000;
                break;
            case CODECType::IAX2_CODEC_G722:
                sd.g722Dec.decode(msg.body(), msg.size(), pcm, 320);
                n = 320; rate = 16000;
                break;
            case CODECType::IAX2_CODEC_SLIN_48K: {
                Transcoder_SLIN_48K dec;
                dec.decode(msg.body(), msg.size(), pcm, 960);
                n = 960; rate = 48000;
                break;
            }
            case CODECType::IAX2_CODEC_OPUS:
                if (!sd.opusDec.decode(msg.body(), msg.size(), pcm, 960))
                    return;
                n = 960; rate = 48000;
                break;
            default:
                return;
        }
        int64_t atMs = (int64_t)(_clock.timeMs() - _allUpMs);
        if (_rxByStamp) {
            // By the sender's timestamp, lined up with the arrival of its first
            // frame: frames that arrive bunched together still get a bucket each
            if (!_stampSet[side]) {
                _stampOffset[side] = atMs - (int64_t)msg.getOrigMs();
                _stampSet[side] = true;
            }
            atMs = max((int64_t)0, (int64_t)msg.getOrigMs() + _stampOffset[side]);
        }
        const unsigned sec = (unsigned)(atMs / _rxBucketMs);
        auto key = make_pair(sec, side);
        auto& powers = _rxPower[key];
        if (powers.empty())
            powers.assign(_hz.size() + 1, 0.0);
        _rxCount[key]++;
        for (unsigned f = 0; f < _hz.size(); f++) {
            double re = 0, im = 0;
            for (unsigned i = 0; i < n; i++) {
                const double x = pcm[i] / 32768.0;
                re += x * cos(2 * M_PI * _hz[f] * i / rate);
                im += x * sin(2 * M_PI * _hz[f] * i / rate);
            }
            // The mean square of the part that is this tone (a sine of amplitude A 
            // is A^2 / 2)
            powers[f] += 2.0 * (re * re + im * im) / ((double)n * n);
        }
        // All of the audio (mean square), ex: to tell whether speech was heard
        double sq = 0;
        for (unsigned i = 0; i < n; i++)
            sq += (pcm[i] / 32768.0) * (pcm[i] / 32768.0);
        powers[_hz.size()] += sq / n;
    }

    // Quiet, speech or the 500 Hz tone? Kept as runs of the same thing; a gap in the 
    // arrival of audio is a G.
    void _classifyRx(const Message& msg) {
        int16_t pcm[320];
        Transcoder_SLIN_16K dec;
        dec.decode(msg.body(), msg.size(), pcm, 320);
        double sq = 0, re = 0, im = 0;
        for (unsigned i = 0; i < 320; i++) {
            const double x = pcm[i] / 32768.0;
            sq += x * x;
            re += x * cos(2 * M_PI * 500.0 * i / 16000.0);
            im += x * sin(2 * M_PI * 500.0 * i / 16000.0);
        }
        const double meanSq = sq / 320;
        const double tonePower = 2.0 * (re * re + im * im) / (320.0 * 320.0);
        char kind = '_';
        if (meanSq > 1e-6) // about -60 dBFS
            kind = (tonePower > 0.6 * meanSq) ? 'T' : 'S';
        const uint64_t now = _clock.timeMs();
        if (_lastClassifiedMs != 0 && now > _lastClassifiedMs + 100) {
            _runs.push_back(make_pair('G', (unsigned)(now - _lastClassifiedMs - 20)));
            _runKind = 0;
        }
        _lastClassifiedMs = now;
        if (kind == _runKind && !_runs.empty())
            _runs.back().second += 20;
        else {
            _runs.push_back(make_pair(kind, 20u));
            _runKind = kind;
        }
    }

    void _talk(unsigned side, uint32_t tickMs) {
        Side& s = _s[side];
        if (!s.up || s.ended)
            return;
        int16_t pcm[BLOCK_SIZE_48K];
        const double subAmp = pow(10.0, _subDb / 20.0);
        // The DCS data: 134.4 bit/s through a low-pass, like a transmitter makes it
        const uint32_t dcsWord = _dcsCode ? amp::SubAudibleDetector::dcsWord(_dcsCode) : 0;
        for (unsigned i = 0; i < BLOCK_SIZE_48K; i++, s.sampleIx++) {
            // (phase that follows on when the frequency changes)
            s.phase += 2.0 * M_PI * _toneHz[side] / 48000.0;
            double v = _amp * sin(s.phase);
            if (_noise[side] == 1) {
                // (a new value at 8 kHz, which is what most CODECs carry)
                if (i % 6 == 0)
                    _hash = 2.0 * rand() / RAND_MAX - 1.0;
                v = _amp * _hash;
            } else if (_noise[side] == 2) {
                v = 0;
                for (int h = 1; h <= 40; h++)
                    v += _amp / 2 * sin(2.0 * M_PI * 60 * h * (s.sampleIx % 48000) / 48000.0 + h * h) / h;
            }
            if (_playing[side])
                v = _playIx[side] < _play[side].size() ? _play[side][_playIx[side]++] / 32768.0 : 0;
            if (_dial[side]) {
                static const double LOW[4] = { 697, 770, 852, 941 }, HIGH[4] = { 1209, 1336, 1477, 1633 };
                const size_t k = std::string("123A456B789C*0#D").find(_dial[side]);
                const double w = 2.0 * M_PI * s.sampleIx / 48000.0;
                v = k > 15 ? 0 : _amp * (sin(w * LOW[k / 4]) + sin(w * HIGH[k % 4])) / 2;
            }
            if (_plHz > 0)
                v += subAmp * sin(2.0 * M_PI * _plHz * s.sampleIx / 48000.0);
            if (_dcsCode) {
                const unsigned bit = (unsigned)(s.sampleIx * 134.4 / 48000.0) % 23;
                double level = ((dcsWord >> bit) & 1) ? 1.0 : -1.0;
                if (_dcsInvert)
                    level = -level;
                s.dcsLp += 0.0322 * (level - s.dcsLp);
                v += subAmp * s.dcsLp;
            }
            pcm[i] = _muted[side] ? 0 : (int16_t)(max(-1.0, min(1.0, v)) * 32767.0);
        }
        uint8_t slin[BLOCK_SIZE_48K * 2];
        Transcoder_SLIN_48K t;
        t.encode(pcm, BLOCK_SIZE_48K, slin, sizeof(slin));
        if (_burstMs > 0) {
            // Held back until the next burst
            if (s.held.empty())
                s.heldSinceMs = _clock.timeMs();
            s.held.push_back({ vector<uint8_t>(slin, slin + sizeof(slin)), tickMs });
            return;
        }
        _send(side, slin, tickMs);
    }

    void _send(unsigned side, const uint8_t* slin, uint32_t tickMs) {
        Side& s = _s[side];
        MessageWrapper m(Message::Type::AUDIO, CODECType::IAX2_CODEC_SLIN_48K,
            BLOCK_SIZE_48K * 2, slin, tickMs, tickMs);
        m.setSource(LINE_ID_TEST, 0);
        m.setDest(LINE_ID_BASE + side, s.callId);
        s.out.consume(m);
    }

    // STREAM_CALLERS_BURST_MS: sends what is held back when its time has come (or now)
    void _flushHeld(unsigned side, bool now) {
        Side& s = _s[side];
        if (s.held.empty() || (!now && _clock.timeMs() < s.heldSinceMs + _burstMs))
            return;
        for (const auto& h : s.held)
            if (s.up && !s.ended)
                _send(side, h.slin.data(), h.tickMs);
        s.held.clear();
    }

    Log& _log;
    Clock& _clock;
    const vector<double> _hz;
    const double _amp;
    const unsigned _n;
    Side _s[MAX_SIDES];
    unsigned _started = 0;
    uint64_t _lastStartMs = 0, _allUpMs = 0;
    unsigned _holdMs = 10000;
    uint64_t _talkMs = 0;
    struct ScriptEvent { uint64_t ms; int call; string action; bool done = false; };
    bool _scriptMode = false;
    vector<ScriptEvent> _script;
    bool _talkOn[MAX_SIDES] = { true, true, true, true, true, true, true, true };
    bool _muted[MAX_SIDES] = { false };
    char _dial[MAX_SIDES] = { 0 };
    vector<int16_t> _play[MAX_SIDES];
    size_t _playIx[MAX_SIDES] = { 0 };
    bool _playing[MAX_SIDES] = { false };
    int _noise[MAX_SIDES] = { 0 };
    double _hash = 0;
    // The tone that each call is sending now (it can be changed by the script)
    double _toneHz[MAX_SIDES] = { 0 };
    unsigned _rxBucketMs = 1000;
    // STREAM_CALLERS_RX_BY_STAMP: buckets by the sender's timestamps
    bool _rxByStamp = false;
    bool _stampSet[MAX_SIDES] = {};
    int64_t _stampOffset[MAX_SIDES] = {};
    unsigned _burstMs = 0;
    deque<char> _pendingKeys[MAX_SIDES];
    uint64_t _nextKeyMs[MAX_SIDES] = { 0 };
    map<pair<unsigned, unsigned>, vector<double>> _rxPower;
    map<pair<unsigned, unsigned>, unsigned> _rxCount;
    unsigned _repeat = 1;
    bool _timeline = false;
    vector<pair<char, unsigned>> _runs;
    char _runKind = 0;
    uint64_t _lastClassifiedMs = 0;
    bool _waitGreeting = false;
    uint64_t _lastRxMs = 0, _talkStartMs = 0;
    double _plHz = 0;
    unsigned _dcsCode = 0;
    bool _dcsInvert = false;
    double _subDb = -25;
    bool _silent = false;
    string _dtmf;
    unsigned _dtmfIx = 0;
};

int main(int argc, const char** argv) {
    if (argc < 4) {
        cerr << "Usage: stream-callers-test <host:port/node> <holdSec> <hz,hz,...> [amplitude]" << endl;
        return 2;
    }
    // A node that only takes private callers needs a user and password
    const string user = getenv("STREAM_CALLERS_USER") ? getenv("STREAM_CALLERS_USER") : "radio";
    const string secret = getenv("STREAM_CALLERS_SECRET") ? getenv("STREAM_CALLERS_SECRET") : "none";
    const string target = "iax:" + user + "@" + argv[1] + "," + secret;
    const unsigned holdMs = (unsigned)(atof(argv[2]) * 1000);
    vector<double> hz;
    {
        stringstream ss(argv[3]);
        string item;
        while (getline(ss, item, ','))
            hz.push_back(atof(item.c_str()));
    }
    const double amp = argc > 4 ? atof(argv[4]) : 0.2;
    if (getenv("STREAM_CALLERS_CODEC")) {
        const string c = getenv("STREAM_CALLERS_CODEC");
        if (c == "ulaw") CODEC = CODECType::IAX2_CODEC_G711_ULAW;
        else if (c == "slin8") CODEC = CODECType::IAX2_CODEC_SLIN_8K;
        else if (c == "slin16") CODEC = CODECType::IAX2_CODEC_SLIN_16K;
        else if (c == "g722") CODEC = CODECType::IAX2_CODEC_G722;
        else if (c == "slin48") CODEC = CODECType::IAX2_CODEC_SLIN_48K;
        else if (c == "opus") CODEC = CODECType::IAX2_CODEC_OPUS;
        else { cerr << "Unknown CODEC " << c << endl; return 2; }
    }
    const unsigned portBase = getenv("STREAM_CALLERS_PORT_BASE") ? atoi(getenv("STREAM_CALLERS_PORT_BASE")) : 4620;
    if (hz.empty() || hz.size() > MAX_SIDES) {
        cerr << "1 to " << MAX_SIDES << " tones" << endl;
        return 2;
    }

    MTLog log;
    NullLog traceLog;
    StdClock clock;
    // Allowed to ask for these (they are off unless they are turned on)
    setCodecEnabled(CODECType::IAX2_CODEC_G722, true);
    setCodecEnabled(CODECType::IAX2_CODEC_OPUS, true);
    setCodecEnabled(CODECType::IAX2_CODEC_SLIN_48K, true);
    Tester tester(log, clock, hz, amp);
    tester.setHoldMs(holdMs);

    std::unique_ptr<LineIAX2> lines[MAX_SIDES];
    vector<Runnable2*> tasks;
    for (unsigned i = 0; i < hz.size(); i++) {
        lines[i] = std::make_unique<LineIAX2>(log, traceLog, clock, LINE_ID_BASE + i,
            tester, nullptr, nullptr, nullptr, nullptr, LINE_ID_TEST, "radio", callSpace[i], 2);
        lines[i]->setAuthenticationRequired(false);
        lines[i]->setAuthenticationChecked(false);
        // A script that says what the calls are linked to (links=) says it itself
        if (getenv("STREAM_CALLERS_SCRIPT") && strstr(getenv("STREAM_CALLERS_SCRIPT"), "links="))
            lines[i]->setLinkReports(false);
        tester.setLine(i, lines[i].get());
        if (lines[i]->open(AF_INET, portBase + i) != 0) {
            log.error("Unable to open line");
            return 3;
        }
        tasks.push_back(lines[i].get());
    }
    tasks.push_back(&tester);

    const uint64_t startMs = clock.timeMs();
    bool timedOut = false;
    EventLoop::run(log, clock, 0, 0, tasks.data(), tasks.size(),
        [&](Log&, Clock&) {
            unsigned side;
            while (tester.nextCallDue(side)) {
                char local[16];
                const unsigned first = getenv("STREAM_CALLERS_FIRST") ? 
                    (unsigned)atoi(getenv("STREAM_CALLERS_FIRST")) : 1001;
                snprintf(local, sizeof(local), "%u", first + side);
                if (lines[side]->call(local, target.c_str(), CODEC) != 0)
                    log.error("Call %u failed to start", side + 1);
            }
            if (tester.isDone())
                return false;
            if (!tester.allUp() && clock.timeMs() > startMs + 20000 + 
                STAGGER_MS * tester.size()) {
                timedOut = true;
                return false;
            }
            return true;
        });

    if (timedOut) {
        cout << "FAIL: calls did not come up" << endl;
        return 1;
    }
    if (tester.anyEnded() && getenv("STREAM_CALLERS_ALLOW_END") == nullptr) {
        cout << "FAIL: a call ended early" << endl;
        return 1;
    }
    tester.printTimeline();
    tester.printRx();
    cout << "callers done" << endl;
    return 0;
}
