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
 * End-to-end test of the parrot listen channel against a running asl-parrot
 * (AMP_PARROT_LISTEN=ON, AMP_PARROT_SESSION_LIMIT_SEC set below the length
 * of this test, ~30).
 *
 * Four calls (SLIN16):
 * - A is an ordinary parrot caller. It talks (1 kHz) for 10 seconds, so the
 *   parrot records it and then plays it back.
 * - L1 and L2 press DTMF 0 to join the listen channel once their parrot
 *   greeting has finished. L2 talks (2 kHz) for 3 seconds while A is talking.
 *
 * Checks:
 * - While the listen channel's prompt plays, L1 hears only the prompt, not
 *   A (who is talking by then).
 * - L1 hears A live (1 kHz) while A talks, once the prompt is over.
 * - While L2 talks, L1 hears L2 (2 kHz) and A's audio drops by the duck
 *   amount (default 20 dB), then comes back.
 * - L1 hears the parrot's playback of A afterwards (the parrot's output).
 * - A never hears L2.
 * - A's session ends at the session limit, but L1/L2 stay connected.
 * - L1 presses 0 again (back to the parrot), talks (1 kHz) for 4 seconds and
 *   hears the parrot play it back; L1 isn't disconnected (its session limit
 *   starts again).
 * - B, a new parrot caller, calls later and talks (3 kHz) while the parrot
 *   greets it: L2 doesn't hear that. Once the greeting is over B talks 
 *   again, and L2 hears it.
 *
 * Usage: parrot-listen-test <host:port/node> [duckDb]
 */
#include <sys/socket.h>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <iostream>
#include <vector>
#include <algorithm>
#include <memory>
#include <functional>
#include <string>

#include "kc1fsz-tools/linux/StdClock.h"
#include "kc1fsz-tools/linux/MTLog.h"

#include "amp/Ampersand.h"
#include "NullLog.h"
#include "LineIAX2.h"
#include "EventLoop.h"
#include "BridgeOut.h"
#include "IAX2Util.h"
#include "Transcoder_SLIN_16K.h"
#include "Transcoder_SLIN_48K.h"

using namespace std;
using namespace kc1fsz;

static const unsigned SIDES = 4;
enum { A = 0, L1 = 1, L2 = 2, B = 3 };
static const char* NAMES[SIDES] = { "A", "L1", "L2", "B" };
static const unsigned LINE_ID_BASE = 1;
static const unsigned LINE_ID_TEST = 20;
static const CODECType CODEC = CODECType::IAX2_CODEC_SLIN_16K;
static const double RATE = 16000;

// Relative to J, the time both listeners have pressed 0
// (A starts while the listeners' prompt is still playing)
static const unsigned A_TALK_START = 2000, A_TALK_END = 16000;
static const unsigned L2_TALK_START = 11000, L2_TALK_END = 14000;
// L1 goes back to the parrot
static const unsigned L1_EXIT = 36000;
static const unsigned L1_TALK_START = 40000, L1_TALK_END = 44000;
// B calls, and talks while it is greeted (relative to B's call coming up)
// (while L1 talks to the parrot: nothing else at 3 kHz is going on)
static const unsigned B_CALL = 40000;
static const unsigned B_GREET_TALK_START = 500, B_GREET_TALK_END = 3000;
// and again once the greeting is over (relative to that)
static const unsigned B_TALK_LEN = 3000;
// (L1's session limit, 30 s from L1_EXIT, is after this)
static const unsigned END_MS = 64500;

static LineIAX2::Call callSpace[SIDES][2];

static double goertzelDb(const int16_t* x, unsigned n, double hz, double rate) {
    const double w = 2.0 * M_PI * hz / rate, c = 2.0 * cos(w);
    double s1 = 0, s2 = 0;
    for (unsigned i = 0; i < n; i++) {
        double win = 0.5 - 0.5 * cos(2.0 * M_PI * i / (n - 1));
        double s0 = x[i] * win + c * s1 - s2;
        s2 = s1; s1 = s0;
    }
    double re = s1 - s2 * cos(w), im = s2 * sin(w);
    return 20.0 * log10(2.0 * sqrt(re * re + im * im) / (n * 0.5) / 32767.0 + 1e-9);
}

struct RxFrame {
    uint64_t ms;
    double db1k, db2k, db3k;
};

class Tester : public MessageConsumer, public Runnable2 {
public:

    Tester(Log& log, Clock& clock) : _log(log), _clock(clock) { }

    void setLine(unsigned side, LineIAX2* l) { _s[side].line = l; }
    void setCallB(std::function<void()> f) { _callB = f; }

    virtual void consume(const Message& msg) {
        const unsigned side = msg.getSourceBusId() - LINE_ID_BASE;
        if (side >= SIDES)
            return;
        Side& s = _s[side];
        if (msg.isSignal(Message::SignalType::CALL_START)) {
            PayloadCallStart p;
            memcpy(&p, msg.body(), std::min((unsigned)sizeof(p), msg.size()));
            s.callId = msg.getSourceCallId();
            s.codec = p.codec;
            s.up = true;
            s.upMs = _clock.timeMs();
            s.out.init(&_log, &_clock);
            s.out.setCodec(p.codec);
            s.out.setSink([&s](const Message& m) { s.line->consume(m); });
            _log.info("%s up", NAMES[side]);
        }
        else if (msg.isSignal(Message::SignalType::CALL_END)) {
            if (s.up && s.endMs == 0) {
                s.endMs = _clock.timeMs();
                _log.info("%s ended", NAMES[side]);
            }
        }
        else if (msg.getType() == Message::Type::AUDIO && msg.size() == 640) {
            int16_t pcm[320];
            s.dec.decode(msg.body(), msg.size(), pcm, 320);
            RxFrame f;
            f.ms = _clock.timeMs();
            f.db1k = goertzelDb(pcm, 320, 1000, RATE);
            f.db2k = goertzelDb(pcm, 320, 2000, RATE);
            f.db3k = goertzelDb(pcm, 320, 3000, RATE);
            s.rx.push_back(f);
            // (a burst: audio after a second or more of none)
            if (s.lastRxMs == 0 || f.ms > s.lastRxMs + 1000)
                s.bursts++;
            s.lastRxMs = f.ms;
        }
    }

    virtual void audioRateTick(uint32_t tickMs) {
        const uint64_t now = _clock.timeMs();
        if (!allUp())
            return;
        // Listeners press 0 once their greeting is over (audio then 1.5s of
        // quiet), or after 15 seconds
        for (unsigned side : { (unsigned)L1, (unsigned)L2 }) {
            Side& s = _s[side];
            if (!s.pressed && ((s.lastRxMs && now > s.lastRxMs + 1500) || now > s.upMs + 15000)) {
                _press(side, '0');
                s.pressed = true;
                _log.info("%s pressed 0", NAMES[side]);
            }
        }
        if (_j == 0 && _s[L1].pressed && _s[L2].pressed) {
            _j = now;
            _log.info("Both listeners joined");
        }
        if (_j == 0)
            return;
        const uint64_t t = now - _j;
        if (t >= L1_EXIT && !_l1Exited) {
            _press(L1, '0');
            _l1Exited = true;
            _log.info("L1 pressed 0 again (back to the parrot)");
        }
        _talk(L1, t >= L1_TALK_START && t < L1_TALK_END, 1000, tickMs);
        _talk(A, t >= A_TALK_START && t < A_TALK_END, 1000, tickMs);
        _talk(L2, t >= L2_TALK_START && t < L2_TALK_END, 2000, tickMs);
        // B
        if (t >= B_CALL && !_bCalled) {
            _bCalled = true;
            _log.info("B calls");
            _callB();
        }
        Side& b = _s[B];
        if (b.up && !b.endMs) {
            const uint64_t tb = now - b.upMs;
            _talk(B, tb >= B_GREET_TALK_START && tb < B_GREET_TALK_END, 3000, tickMs);
            // The greeting is over when B has heard both parts of it ("Parrot
            // connected", and after a pause the rest) and then 1.5s of quiet
            if (_bGreeted == 0 && b.bursts >= 2 && now > b.lastRxMs + 1500) {
                _bGreeted = now;
                _log.info("B's greeting is over");
            }
            _talk(B, _bGreeted && now >= _bGreeted && now < _bGreeted + B_TALK_LEN, 3000, tickMs);
        }
    }

    bool isDone() const { return _j != 0 && _clock.timeMs() > _j + END_MS; }
    bool allUp() const { return _s[A].up && _s[L1].up && _s[L2].up; }
    bool bUp() const { return _s[B].up; }

    bool report(double duckDb) {
        bool ok = true;
        auto fail = [&ok](const char* what) { cout << "FAIL: " << what << endl; ok = false; };
        auto median = [](vector<double> v) {
            if (v.empty()) return -200.0;
            sort(v.begin(), v.end());
            return v[v.size() / 2];
        };
        // Median levels heard by a side in a window (relative to J)
        auto window = [&](unsigned side, unsigned from, unsigned to, bool twoK, unsigned* n) {
            vector<double> v;
            for (const auto& f : _s[side].rx)
                if (f.ms >= _j + from && f.ms < _j + to)
                    v.push_back(twoK ? f.db2k : f.db1k);
            if (n) *n = v.size();
            return median(v);
        };
        unsigned n1, n2, n3, n4;
        const double before = window(L1, 8000, 10800, false, &n1);
        const double during = window(L1, 11500, 13800, false, &n2);
        const double talker = window(L1, 11500, 13800, true, 0);
        const double after = window(L1, 14800, 15900, false, &n3);
        // The playback: A stops at 16s, the parrot waits 5s of silence,
        // reports levels, then plays back 10s
        // (when it starts depends on how long the speech before it is: count
        // the frames of A's tone from A's end until L1 leaves)
        unsigned playbackFrames = 0;
        for (const auto& f : _s[L1].rx)
            if (f.ms >= _j + A_TALK_END + 1000 && f.ms < _j + L1_EXIT && f.db1k > -30)
                playbackFrames++;
        n4 = playbackFrames;

        // The prompt: A's tone (steady at about -12 dBFS) isn't heard under it
        unsigned promptFrames = 0, promptTone = 0;
        for (const auto& f : _s[L1].rx)
            if (f.ms >= _j + A_TALK_START + 500 && f.ms < _j + A_TALK_START + 2500) {
                promptFrames++;
                if (f.db1k > -16)
                    promptTone++;
            }
        cout << "-----------------------------------------------------------" << endl;
        cout << "L1 during its prompt (A talking): " << promptFrames << " frames, " 
             << promptTone << " with A's tone" << endl;
        if (promptFrames < 50 || promptTone > promptFrames / 10) fail("L1 hears A during its prompt");
        cout << "L1 hears A live: " << before << " dBFS (" << n1 << " frames)" << endl;
        cout << "L1 while L2 talks: A " << during << " dBFS, L2 " << talker
             << " dBFS (" << n2 << " frames), duck " << (before - during)
             << " dB (set " << duckDb << ")" << endl;
        cout << "L1 after L2 stops: A " << after << " dBFS (" << n3 << " frames)" << endl;
        cout << "L1 hears the playback: " << n4 << " frames of A's tone" << endl;
        // L2 could only reach A while L2 talks, or in A's playback (if it 
        // had been recorded). The parrot's spoken prompts have 2 kHz content,
        // so the rest of the call isn't checked.
        double a2k = -200;
        unsigned aFramesTalk = 0;
        for (const auto& f : _s[A].rx)
            if (f.ms >= _j + L2_TALK_START && f.ms < _j + L2_TALK_END + 500) {
                a2k = std::max(a2k, f.db2k);
                aFramesTalk++;
            }
        const double a2kPlayback = window(A, 25000, 31000, true, 0);
        cout << "A while L2 talks: " << aFramesTalk << " frames, loudest 2 kHz " << a2k
             << " dBFS; 2 kHz in A's playback " << a2kPlayback << " dBFS" << endl;
        cout << "A ended " << (_s[A].endMs ? (long long)(_s[A].endMs - _s[A].upMs) : -1LL)
             << " ms after connecting; L1 ended " << (_s[L1].endMs ? "yes" : "no")
             << ", L2 ended " << (_s[L2].endMs ? "yes" : "no")
             << " (connected " << (_clock.timeMs() - _s[L1].upMs) / 1000 << " s)" << endl;

        if (n1 < 100 || before < -30) fail("L1 doesn't hear A live");
        if (n2 < 80 || talker < -30) fail("L1 doesn't hear L2");
        if (fabs((before - during) - duckDb) > 3.0) fail("duck amount");
        if (n3 < 30 || fabs(after - before) > 3.0) fail("A doesn't come back after L2 stops");
        if (n4 < 250) fail("L1 doesn't hear the playback");
        if (a2k > -50 || a2kPlayback > -50) fail("A hears L2");
        if (_s[A].endMs == 0) fail("A's session didn't end at the limit");
        // L1 back in the parrot: its own playback, after it stops talking (5 s
        // of quiet, the level report, then the 4 s recording)
        unsigned l1Back = 0;
        for (const auto& f : _s[L1].rx)
            if (f.ms >= _j + L1_TALK_END + 1000 && f.db1k > -30)
                l1Back++;
        cout << "L1 back in the parrot: " << l1Back << " frames of its playback" << endl;
        if (l1Back < 150) fail("L1 didn't get back to the parrot");
        if (_s[L1].endMs || _s[L2].endMs) fail("a listener was disconnected");
        // B: L2 doesn't hear it during B's greeting, and does after
        const uint64_t bUp = _s[B].upMs;
        unsigned bGreetFrames = 0, bGreetHeard = 0, bLaterFrames = 0, bLaterHeard = 0;
        for (const auto& f : _s[L2].rx) {
            if (bUp && f.ms >= bUp + B_GREET_TALK_START + 300 && f.ms < bUp + B_GREET_TALK_END) {
                bGreetFrames++;
                if (f.db3k > -30) bGreetHeard++;
            }
            if (_bGreeted && f.ms >= _bGreeted + 300 && f.ms < _bGreeted + B_TALK_LEN) {
                bLaterFrames++;
                if (f.db3k > -30) bLaterHeard++;
            }
        }
        double bGreetMax = -200, bLaterMed = -200;
        {
            vector<double> later;
            for (const auto& f : _s[L2].rx) {
                if (bUp && f.ms >= bUp + B_GREET_TALK_START + 300 && f.ms < bUp + B_GREET_TALK_END)
                    bGreetMax = std::max(bGreetMax, f.db3k);
                if (_bGreeted && f.ms >= _bGreeted + 300 && f.ms < _bGreeted + B_TALK_LEN)
                    later.push_back(f.db3k);
            }
            bLaterMed = median(later);
        }
        cout << "B up at J+" << (bUp ? (long long)(bUp - _j) : -1LL) << " ms, greeted at J+"
             << (_bGreeted ? (long long)(_bGreeted - _j) : -1LL) << " ms" << endl;
        cout << "L2 while B talks during its greeting: " << bGreetHeard << " of " << bGreetFrames
             << " frames with B's tone (loudest " << bGreetMax << " dBFS); after the greeting: " 
             << bLaterHeard << " of " << bLaterFrames << " (median " << bLaterMed << " dBFS)" << endl;
        if (!bUp) fail("B's call didn't come up");
        else if (!_bGreeted) fail("B's greeting didn't end");
        else {
            if (bGreetFrames < 50 || bGreetHeard > 0) fail("L2 hears B during B's greeting");
            if (bLaterFrames < 50 || bLaterHeard < bLaterFrames * 8 / 10) fail("L2 doesn't hear B after B's greeting");
        }
        cout << (ok ? "PASS" : "FAIL") << endl;
        return ok;
    }

private:

    struct Side {
        LineIAX2* line = nullptr;
        bool up = false;
        unsigned callId = 0;
        CODECType codec = CODECType::IAX2_CODEC_UNKNOWN;
        uint64_t upMs = 0, endMs = 0, lastRxMs = 0;
        bool pressed = false;
        unsigned bursts = 0;
        BridgeOut out;
        Transcoder_SLIN_16K dec;
        vector<RxFrame> rx;
        uint64_t sampleIx = 0;
    };

    void _press(unsigned side, char symbol) {
        Side& s = _s[side];
        PayloadDtmfGen p;
        p.symbol = symbol;
        MessageWrapper m(Message::Type::SIGNAL, Message::SignalType::DTMF_GEN,
            sizeof(p), (const uint8_t*)&p, 0, 0);
        m.setSource(LINE_ID_TEST, 0);
        m.setDest(LINE_ID_BASE + side, s.callId);
        s.line->consume(m);
    }

    void _talk(unsigned side, bool on, double hz, uint32_t tickMs) {
        Side& s = _s[side];
        if (!on || !s.up || s.endMs)
            return;
        int16_t pcm[BLOCK_SIZE_48K];
        for (unsigned i = 0; i < BLOCK_SIZE_48K; i++, s.sampleIx++)
            pcm[i] = (int16_t)(0.25 * 32767.0 * sin(2.0 * M_PI * hz * s.sampleIx / 48000.0));
        uint8_t slin[BLOCK_SIZE_48K * 2];
        Transcoder_SLIN_48K t;
        t.encode(pcm, BLOCK_SIZE_48K, slin, sizeof(slin));
        MessageWrapper m(Message::Type::AUDIO, CODECType::IAX2_CODEC_SLIN_48K,
            sizeof(slin), slin, tickMs, tickMs);
        m.setSource(LINE_ID_TEST, 0);
        m.setDest(LINE_ID_BASE + side, s.callId);
        s.out.consume(m);
    }

    Log& _log;
    Clock& _clock;
    Side _s[SIDES];
    uint64_t _j = 0;
    bool _l1Exited = false;
    std::function<void()> _callB;
    bool _bCalled = false;
    uint64_t _bGreeted = 0;
};

int main(int argc, const char** argv) {
    if (argc < 2) {
        cerr << "Usage: parrot-listen-test <host:port/node> [duckDb]" << endl;
        return 2;
    }
    const string target = string("iax:radio@") + argv[1] + ",none";
    const double duckDb = argc > 2 ? atof(argv[2]) : 20.0;

    MTLog log;
    NullLog traceLog;
    StdClock clock;
    Tester tester(log, clock);

    std::unique_ptr<LineIAX2> lines[SIDES];
    for (unsigned i = 0; i < SIDES; i++) {
        lines[i] = std::make_unique<LineIAX2>(log, traceLog, clock, LINE_ID_BASE + i,
            tester, nullptr, nullptr, nullptr, nullptr, LINE_ID_TEST, "radio", callSpace[i], 2);
        lines[i]->setAuthenticationRequired(false);
        lines[i]->setAuthenticationChecked(false);
        tester.setLine(i, lines[i].get());
        if (lines[i]->open(AF_INET, 4610 + i) != 0) {
            log.error("Unable to open line");
            return 3;
        }
        if (i == B)
            continue;
        char local[16];
        snprintf(local, sizeof(local), "%u", 1001 + i);
        if (lines[i]->call(local, target.c_str(), CODEC) != 0) {
            log.error("Call failed to start");
            return 3;
        }
    }
    tester.setCallB([&]() {
        if (lines[B]->call("1004", target.c_str(), CODEC) != 0)
            log.error("B's call failed to start");
    });

    const uint64_t startMs = clock.timeMs();
    bool timedOut = false;
    Runnable2* tasks[] = { lines[0].get(), lines[1].get(), lines[2].get(), lines[3].get(), &tester };
    EventLoop::run(log, clock, 0, 0, tasks, std::size(tasks),
        [&](Log&, Clock&) {
            if (tester.isDone())
                return false;
            if (!tester.allUp() && clock.timeMs() > startMs + 10000) {
                timedOut = true;
                return false;
            }
            return true;
        });

    if (timedOut) {
        cout << "FAIL: calls did not come up" << endl;
        return 1;
    }
    return tester.report(duckDb) ? 0 : 1;
}
