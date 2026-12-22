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
 * amp-load: a load test for a hub. Opens many calls to one node, has some of
 * them talk (each its own steady tone) and measures, for every call that
 * should hear them, how much of the audio arrives and how big the gaps in it
 * are. Prints a line every few seconds and a RESULT line at the end (and a CSV
 * row with --csv).
 *
 *   amp-load <host:port/node> [--calls N] [--codec ulaw] [--talkers K|all]
 *       [--seconds S] [--rate R] [--port-base P] [--first-node F]
 *       [--user U --secret S] [--interval S] [--label TEXT] [--csv FILE]
 *       [--others-talking M]
 *
 * Several of these can share a test (for more calls than one core can drive):
 * each with its own --port-base and --first-node, and --others-talking for the
 * calls talking in the others, so that its own calls know they should hear them.
 *
 * The calls come from node numbers F, F+1, ... (1001 by default), which
 * aren't registered: the node under test needs AMP_NODE<n>_AUTHMODE=OPEN (or
 * AMP_IAX_AUTHMODE=OPEN). Each call has its own UDP port, from P (5000).
 */
#include <sys/socket.h>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#include "kc1fsz-tools/linux/StdClock.h"
#include "kc1fsz-tools/linux/MTLog.h"

#include "amp/Ampersand.h"
#include "NullLog.h"
#include "LineIAX2.h"
#include "EventLoop.h"
#include "BridgeOut.h"
#include "IAX2Util.h"
#include "Transcoder_SLIN_48K.h"

using namespace std;
using namespace kc1fsz;

static const unsigned MAX_CALLS = 1000;
static const unsigned LINE_ID_BASE = 1;
static const unsigned LINE_ID_TEST = MAX_CALLS + 10;
// Audio is counted from this long after all calls are up
static const unsigned SETTLE_MS = 3000;
// A gap this long (from one frame to the next) means frames were lost or late
static const unsigned GAP_MS = 60;

struct Options {
    string target;
    unsigned calls = 16;
    string codecName = "ulaw";
    CODECType codec = CODECType::IAX2_CODEC_G711_ULAW;
    unsigned talkers = 1;
    unsigned othersTalking = 0;
    unsigned seconds = 60;
    double rate = 10;
    unsigned portBase = 5000;
    unsigned firstNode = 1001;
    string user = "radio", secret = "none";
    unsigned intervalSec = 10;
    string label;
    string csv;
};

class Load : public MessageConsumer, public Runnable2 {
public:

    struct Call {
        unique_ptr<LineIAX2::Call[]> space;
        unique_ptr<LineIAX2> line;
        BridgeOut out;
        unsigned callId = 0;
        bool started = false, up = false, ended = false;
        bool talks = false;
        // The tone (a whole number of cycles in 20 ms, so each frame is the same)
        vector<uint8_t> frame;
        // What arrived
        uint64_t lastRxMs = 0;
        unsigned rxFrames = 0, rxFramesTotal = 0;
        unsigned gaps = 0, gapsTotal = 0;
        unsigned maxGapMs = 0, maxGapMsTotal = 0;
    };

    Load(Log& log, Clock& clock, const Options& o) : _log(log), _clock(clock), _o(o), _calls(o.calls) { 
        for (unsigned i = 0; i < o.calls; i++) {
            Call& c = _calls[i];
            c.talks = i < o.talkers;
            const double hz = 300.0 + 50.0 * (i % 40);
            int16_t pcm[BLOCK_SIZE_48K];
            for (unsigned k = 0; k < BLOCK_SIZE_48K; k++)
                pcm[k] = (int16_t)(0.2 * 32767.0 * sin(2.0 * M_PI * hz * k / 48000.0));
            c.frame.resize(BLOCK_SIZE_48K * 2);
            Transcoder_SLIN_48K t;
            t.encode(pcm, BLOCK_SIZE_48K, c.frame.data(), c.frame.size());
        }
    }

    Call& call(unsigned i) { return _calls[i]; }

    // Calls that should hear audio: all of them when someone else talks
    bool shouldHear(unsigned i) const {
        const unsigned others = _o.talkers - (_calls[i].talks ? 1 : 0) + _o.othersTalking;
        return others > 0;
    }

    virtual void consume(const Message& msg) {
        const unsigned i = msg.getSourceBusId() - LINE_ID_BASE;
        if (i >= _calls.size())
            return;
        Call& c = _calls[i];
        if (msg.isSignal(Message::SignalType::CALL_START)) {
            PayloadCallStart p;
            memcpy(&p, msg.body(), std::min((unsigned)sizeof(p), msg.size()));
            c.callId = msg.getSourceCallId();
            c.up = true;
            c.out.init(&_log, &_clock);
            c.out.setCodec(p.codec);
            LineIAX2* line = c.line.get();
            c.out.setSink([line](const Message& m) { line->consume(m); });
            _upCount++;
        }
        else if (msg.getType() == Message::Type::AUDIO) {
            const uint64_t now = _clock.timeMs();
            if (_measuring(now)) {
                if (c.lastRxMs != 0) {
                    const unsigned gap = (unsigned)(now - c.lastRxMs);
                    if (gap >= GAP_MS) {
                        c.gaps++;
                        c.gapsTotal++;
                    }
                    c.maxGapMs = max(c.maxGapMs, gap);
                    c.maxGapMsTotal = max(c.maxGapMsTotal, gap);
                }
                c.rxFrames++;
                c.rxFramesTotal++;
            }
            c.lastRxMs = now;
        }
        else if (msg.isSignal(Message::SignalType::CALL_END)) {
            if (c.up && !c.ended) {
                c.ended = true;
                _endedCount++;
                _log.info("Call %u (node %u) was ended", i + 1, _o.firstNode + i);
            }
        }
    }

    virtual void audioRateTick(uint32_t tickMs) {
        const uint64_t now = _clock.timeMs();
        if (_allUpMs == 0 && _upCount == _calls.size()) {
            _allUpMs = now;
            _log.info("All %u calls up in %.1f s", (unsigned)_calls.size(), (now - _startMs) / 1000.0);
            _lastReportMs = now + SETTLE_MS;
        }
        for (unsigned i = 0; i < _calls.size(); i++) {
            Call& c = _calls[i];
            if (!c.talks || !c.up || c.ended)
                continue;
            MessageWrapper m(Message::Type::AUDIO, CODECType::IAX2_CODEC_SLIN_48K,
                BLOCK_SIZE_48K * 2, c.frame.data(), tickMs, tickMs);
            m.setSource(LINE_ID_TEST, 0);
            m.setDest(LINE_ID_BASE + i, c.callId);
            c.out.consume(m);
        }
        if (_allUpMs != 0 && now >= _lastReportMs + _o.intervalSec * 1000) {
            _report(now - _lastReportMs, false);
            _lastReportMs = now;
        }
    }

    // The main loop starts the calls at the rate asked for
    void startCalls() {
        const uint64_t now = _clock.timeMs();
        if (_startMs == 0)
            _startMs = now;
        const unsigned due = min((unsigned)_calls.size(), 
            1 + (unsigned)((now - _startMs) * _o.rate / 1000.0));
        while (_started < due) {
            Call& c = _calls[_started];
            char local[16];
            snprintf(local, sizeof(local), "%u", _o.firstNode + _started);
            const string target = "iax:" + _o.user + "@" + _o.target + "," + _o.secret;
            if (c.line->call(local, target.c_str(), _o.codec) != 0)
                _log.error("Call %u failed to start", _started + 1);
            c.started = true;
            _started++;
        }
    }

    // Ends every call that is up (the node frees its places for the next run)
    void hangUpAll() {
        for (auto& c : _calls)
            if (c.up && !c.ended) {
                c.line->dropCall(c.callId);
                c.ended = true;
            }
    }

    // Not all came up in time: measured anyway, with the calls that did
    void startWithoutAll() {
        if (_allUpMs != 0)
            return;
        _allUpMs = _clock.timeMs();
        _lastReportMs = _allUpMs + SETTLE_MS;
        _log.info("Only %u of %u calls came up: measuring with those", _upCount, (unsigned)_calls.size());
    }

    bool allUp() const { return _allUpMs != 0; }
    bool done() const { 
        return _allUpMs != 0 && _clock.timeMs() >= _allUpMs + SETTLE_MS + _o.seconds * 1000ULL; 
    }
    unsigned upCount() const { return _upCount; }
    uint64_t startMs() const { return _startMs; }
    uint64_t allUpMs() const { return _allUpMs; }

    // The whole measurement
    void finish(const string& outcome) {
        const uint64_t spanMs = _allUpMs ? min<uint64_t>(_o.seconds * 1000ULL, 
            _clock.timeMs() > _allUpMs + SETTLE_MS ? _clock.timeMs() - _allUpMs - SETTLE_MS : 0) : 0;
        Stats s = _stats(spanMs, true);
        char line[1024];
        snprintf(line, sizeof(line), 
            "RESULT outcome=%s label=%s calls=%u codec=%s talkers=%u seconds=%.0f up=%u ended=%u "
            "setup_s=%.1f listeners=%u audio_pct_avg=%.2f audio_pct_min=%.2f calls_under_99pct=%u "
            "gaps=%u calls_with_gaps=%u max_gap_ms=%u",
            outcome.c_str(), _o.label.empty() ? "-" : _o.label.c_str(), (unsigned)_calls.size(), 
            _o.codecName.c_str(), _o.talkers, spanMs / 1000.0, _upCount, _endedCount,
            _allUpMs ? (_allUpMs - _startMs) / 1000.0 : -1.0, s.listeners, s.avgPct, s.minPct, s.under99,
            s.gaps, s.callsWithGaps, s.maxGapMs);
        cout << line << endl;
        if (!_o.csv.empty()) {
            const bool fresh = !ifstream(_o.csv).good();
            ofstream f(_o.csv, ios::app);
            if (fresh)
                f << "time,label,outcome,calls,codec,talkers,seconds,up,ended,setup_s,listeners,"
                     "audio_pct_avg,audio_pct_min,calls_under_99pct,gaps,calls_with_gaps,max_gap_ms\n";
            char row[512];
            const time_t t = time(nullptr);
            char ts[32];
            strftime(ts, sizeof(ts), "%Y-%m-%dT%H:%M:%S", localtime(&t));
            snprintf(row, sizeof(row), "%s,%s,%s,%u,%s,%u,%.0f,%u,%u,%.1f,%u,%.2f,%.2f,%u,%u,%u,%u\n",
                ts, _o.label.c_str(), outcome.c_str(), (unsigned)_calls.size(), _o.codecName.c_str(), 
                _o.talkers, spanMs / 1000.0, _upCount, _endedCount, 
                _allUpMs ? (_allUpMs - _startMs) / 1000.0 : -1.0, s.listeners, s.avgPct, s.minPct, 
                s.under99, s.gaps, s.callsWithGaps, s.maxGapMs);
            f << row;
        }
    }

private:

    struct Stats {
        unsigned listeners = 0;
        double avgPct = 0, minPct = 0;
        unsigned under99 = 0, gaps = 0, callsWithGaps = 0, maxGapMs = 0;
    };

    bool _measuring(uint64_t now) const { return _allUpMs != 0 && now >= _allUpMs + SETTLE_MS; }

    Stats _stats(uint64_t spanMs, bool total) const {
        Stats s;
        const double expected = spanMs / 20.0;
        double sum = 0;
        s.minPct = 100;
        for (unsigned i = 0; i < _calls.size(); i++) {
            const Call& c = _calls[i];
            // (a call that never came up isn't listening; one dropped on the way is)
            if (!shouldHear(i) || !c.up)
                continue;
            s.listeners++;
            const unsigned frames = total ? c.rxFramesTotal : c.rxFrames;
            const double pct = expected > 0 ? min(100.0, 100.0 * frames / expected) : 0;
            sum += pct;
            s.minPct = min(s.minPct, pct);
            if (pct < 99.0)
                s.under99++;
            const unsigned g = total ? c.gapsTotal : c.gaps;
            s.gaps += g;
            if (g > 0)
                s.callsWithGaps++;
            s.maxGapMs = max(s.maxGapMs, total ? c.maxGapMsTotal : c.maxGapMs);
        }
        if (s.listeners)
            s.avgPct = sum / s.listeners;
        else
            s.minPct = 0;
        return s;
    }

    void _report(uint64_t spanMs, bool total) {
        Stats s = _stats(spanMs, total);
        char line[512];
        snprintf(line, sizeof(line), "STATUS t=%.0fs up=%u/%u ended=%u audio %.2f%% on average, "
            "%.2f%% at worst, %u calls under 99%%, %u gaps over %u ms in %u calls, longest %u ms",
            (_clock.timeMs() - _allUpMs - SETTLE_MS) / 1000.0, _upCount - _endedCount, 
            (unsigned)_calls.size(), _endedCount, s.avgPct, s.minPct, s.under99, s.gaps, GAP_MS, 
            s.callsWithGaps, s.maxGapMs);
        cout << line << endl;
        for (auto& c : _calls) {
            c.rxFrames = 0;
            c.gaps = 0;
            c.maxGapMs = 0;
        }
    }

    Log& _log;
    Clock& _clock;
    const Options _o;
    vector<Call> _calls;
    unsigned _started = 0, _upCount = 0, _endedCount = 0;
    uint64_t _startMs = 0, _allUpMs = 0, _lastReportMs = 0;
};

static void usage() {
    cerr << "Usage: amp-load <host:port/node> [--calls N] [--codec ulaw|slin8|slin16|g722|slin48|opus]\n"
            "    [--talkers K|all] [--seconds S] [--rate CALLS_PER_SEC] [--port-base P]\n"
            "    [--first-node F] [--user U] [--secret S] [--interval SEC] [--label TEXT] [--csv FILE]\n"
            "    [--others-talking M]\n";
}

int main(int argc, const char** argv) {
    Options o;
    if (argc < 2 || argv[1][0] == '-') {
        usage();
        return 2;
    }
    o.target = argv[1];
    bool talkersAll = false;
    for (int i = 2; i < argc; i++) {
        const string a = argv[i];
        if (i + 1 >= argc) {
            usage();
            return 2;
        }
        const string v = argv[++i];
        if (a == "--calls") o.calls = atoi(v.c_str());
        else if (a == "--codec") o.codecName = v;
        else if (a == "--talkers") { if (v == "all") talkersAll = true; else o.talkers = atoi(v.c_str()); }
        else if (a == "--seconds") o.seconds = atoi(v.c_str());
        else if (a == "--rate") o.rate = atof(v.c_str());
        else if (a == "--port-base") o.portBase = atoi(v.c_str());
        else if (a == "--first-node") o.firstNode = atoi(v.c_str());
        else if (a == "--user") o.user = v;
        else if (a == "--secret") o.secret = v;
        else if (a == "--interval") o.intervalSec = max(1, atoi(v.c_str()));
        else if (a == "--label") o.label = v;
        else if (a == "--csv") o.csv = v;
        else if (a == "--others-talking") o.othersTalking = atoi(v.c_str());
        else { usage(); return 2; }
    }
    if (o.calls < 1 || o.calls > MAX_CALLS) {
        cerr << "--calls is 1 to " << MAX_CALLS << endl;
        return 2;
    }
    if (talkersAll)
        o.talkers = o.calls;
    o.talkers = min(o.talkers, o.calls);
    if (o.rate <= 0)
        o.rate = 10;
    const string& c = o.codecName;
    if (c == "ulaw") o.codec = CODECType::IAX2_CODEC_G711_ULAW;
    else if (c == "slin8") o.codec = CODECType::IAX2_CODEC_SLIN_8K;
    else if (c == "slin16") o.codec = CODECType::IAX2_CODEC_SLIN_16K;
    else if (c == "g722") o.codec = CODECType::IAX2_CODEC_G722;
    else if (c == "slin48") o.codec = CODECType::IAX2_CODEC_SLIN_48K;
    else if (c == "opus") o.codec = CODECType::IAX2_CODEC_OPUS;
    else { cerr << "Unknown CODEC " << c << endl; return 2; }

    MTLog log;
    NullLog traceLog;
    StdClock clock;
    setCodecEnabled(CODECType::IAX2_CODEC_G722, true);
    setCodecEnabled(CODECType::IAX2_CODEC_OPUS, true);
    setCodecEnabled(CODECType::IAX2_CODEC_SLIN_48K, true);
    // (whether this program kept up: if it didn't, the numbers are about it, not the node)
    EventLoop::setStatsLog(true);

    log.info("amp-load: %u calls to %s, %s, %u talking, %u s (after all are up), %.1f calls/s",
        o.calls, o.target.c_str(), o.codecName.c_str(), o.talkers, o.seconds, o.rate);
    Load load(log, clock, o);
    vector<Runnable2*> tasks;
    for (unsigned i = 0; i < o.calls; i++) {
        Load::Call& call = load.call(i);
        call.space.reset(new LineIAX2::Call[2]);
        call.line = make_unique<LineIAX2>(log, traceLog, clock, LINE_ID_BASE + i,
            load, nullptr, nullptr, nullptr, nullptr, LINE_ID_TEST, "radio", call.space.get(), 2);
        call.line->setAuthenticationRequired(false);
        call.line->setAuthenticationChecked(false);
        if (call.line->open(AF_INET, o.portBase + i) != 0) {
            log.error("Can't open UDP port %u", o.portBase + i);
            return 3;
        }
        tasks.push_back(call.line.get());
    }
    tasks.push_back(&load);

    // Calls that aren't all up after this long: the node didn't take them
    const uint64_t setupLimitMs = 30000 + (uint64_t)(1000.0 * o.calls / o.rate);
    string outcome = "ok";
    bool finished = false;
    uint64_t hangUpMs = 0;
    EventLoop::run(log, clock, 0, 0, tasks.data(), tasks.size(),
        [&](Log&, Clock&) {
            // Hung up: a little while for the hangups to go out and be answered
            if (hangUpMs != 0)
                return clock.timeMs() < hangUpMs + 2000;
            load.startCalls();
            if (load.done())
                finished = true;
            else if (!load.allUp() && clock.timeMs() > load.startMs() + setupLimitMs) {
                outcome = "not_all_up";
                load.startWithoutAll();
            }
            if (finished) {
                load.finish(outcome);
                load.hangUpAll();
                hangUpMs = clock.timeMs();
            }
            return true;
        });
    return outcome == "ok" ? 0 : 1;
}
