/**
 * Copyright (C) 2026, Ampersand project contributors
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
 * End-to-end call test against a conference node (ex: amp-hub).
 *
 * Places two IAX2 calls (A and B) into the target node with the requested
 * CODEC. After the calls settle, A sends a two-tone signal (1 kHz and 15 kHz,
 * each at -12 dBFS) through the normal BridgeOut encoder, optionally dropping
 * every Nth frame to simulate network loss. B's raw voice frames are decoded
 * without any jitter buffer or PLC on this side, so what is measured is
 * exactly what the node sent:
 *
 * - The negotiated CODEC.
 * - Frames received during the tone, and any gaps in their timestamps.
 *   A gap means the node had nothing to send for that 20ms (ex: a lost
 *   frame that wasn't concealed).
 * - The 1 kHz and 15 kHz levels (15 kHz only for 48K CODECs).
 * - Frames where the 1 kHz level drops more than 6 dB below the median.
 *
 * App greeting mode: places one call as an app (USERNAME allstar-public, 
 * CALLING_NAME from CALL_TEST_APP_NAME, default testtok/N0CALL;
 * LineIAX2 limits it to 15 characters), sends 
 * nothing, and checks that the node plays its app greeting to the caller:
 * starting after delayMs, lasting about greetingMs, and a 1 kHz tone at
 * -12 dBFS (see --write-tone-wav).
 *
 * Usage: call-test <target> <codec> [dropEvery] [toneSec]
 *        call-test <target> app-greeting <delayMs> <greetingMs>
 *        call-test <target> answer      (one call; passes if it is answered)
 *        call-test --write-tone-wav <path> <seconds>   (8 kHz, 1 kHz, -12 dBFS)
 *   target: iax:radio@127.0.0.1:4569/999999,none
 *   codec: ulaw, slin8, slin16, g722, opus, slin48
 *   dropEvery: drop every Nth frame sent by A (0 = no loss)
 *   The local IAX ports are 4600/4601, or CALL_TEST_PORT and +1.
 *
 * Exit code 0 if the checks pass (see the end of main).
 */
#include <sys/socket.h>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <iostream>
#include <vector>
#include <algorithm>
#include <memory>

#include "kc1fsz-tools/linux/StdClock.h"
#include "kc1fsz-tools/linux/MTLog.h"

#include "amp/Ampersand.h"
#include "NullLog.h"
#include "LineIAX2.h"
#include "EventLoop.h"
#include "BridgeOut.h"
#include "IAX2Util.h"
#include "Transcoder_G711_ULAW.h"
#include "Transcoder_SLIN_8K.h"
#include "Transcoder_SLIN_16K.h"
#include "Transcoder_SLIN_48K.h"
#include "Transcoder_G722.h"
#include "Transcoder_Opus.h"

using namespace std;
using namespace kc1fsz;

// Two lines, since a line allows only one call to a given node
static const unsigned LINE_ID_IAX_A = 1;
static const unsigned LINE_ID_IAX_B = 3;
static const unsigned LINE_ID_TEST = 2;
static const unsigned MAX_CALLS = 4;
static const double TONE_LOW_HZ = 1000;
static const double TONE_HIGH_HZ = 15000;
// -12 dBFS each
static const double TONE_AMP = 0.25;
// Time from both calls up to the start of the tone (lets announcements finish)
static const unsigned SETTLE_MS = 4000;
// Part of the tone that is skipped before measuring (jitter buffer, filters)
static const unsigned MEASURE_SKIP_MS = 1500;

static LineIAX2::Call callSpaceA[MAX_CALLS];
static LineIAX2::Call callSpaceB[MAX_CALLS];

/**
 * @returns The amplitude of the hz component in dBFS (a full scale sine
 * is 0 dB).
 */
static double goertzelDb(const int16_t* x, unsigned n, double hz, double rate) {
    const double w = 2.0 * M_PI * hz / rate;
    const double c = 2.0 * cos(w);
    double s1 = 0, s2 = 0;
    for (unsigned i = 0; i < n; i++) {
        // Hann window to keep leakage from the other tone down
        double win = 0.5 - 0.5 * cos(2.0 * M_PI * i / (n - 1));
        double s0 = x[i] * win + c * s1 - s2;
        s2 = s1;
        s1 = s0;
    }
    double re = s1 - s2 * cos(w), im = s2 * sin(w);
    // The Hann window has a coherent gain of 0.5
    double amp = 2.0 * sqrt(re * re + im * im) / (n * 0.5);
    return 20.0 * log10(amp / 32767.0 + 1e-9);
}

static CODECType parseCodec(const char* s) {
    if (strcmp(s, "ulaw") == 0) return CODECType::IAX2_CODEC_G711_ULAW;
    if (strcmp(s, "slin8") == 0) return CODECType::IAX2_CODEC_SLIN_8K;
    if (strcmp(s, "slin16") == 0) return CODECType::IAX2_CODEC_SLIN_16K;
    if (strcmp(s, "g722") == 0) return CODECType::IAX2_CODEC_G722;
    if (strcmp(s, "opus") == 0) return CODECType::IAX2_CODEC_OPUS;
    if (strcmp(s, "slin48") == 0) return CODECType::IAX2_CODEC_SLIN_48K;
    return CODECType::IAX2_CODEC_UNKNOWN;
}

/**
 * The test side of the IAX line: gets the call/voice messages from
 * LineIAX2 and generates A's audio.
 */
class TestEndpoint : public MessageConsumer, public Runnable2 {
public:

    TestEndpoint(Log& log, Clock& clock) : _log(log), _clock(clock) { }

    void setLine(LineIAX2* line) { _line = line; }
    void setDropEvery(unsigned n) { _dropEvery = n; }
    void setToneMs(unsigned ms) { _toneMs = ms; }
    void setAppMode(unsigned delayMs, unsigned lenMs) { 
        _appMode = true; _appDelayMs = delayMs; _appLenMs = lenMs; 
    }
    void setAnswerOnly() { _appMode = true; _answerOnly = true; }

    // ----- MessageConsumer --------------------------------------------------

    virtual void consume(const Message& msg) {
        if (msg.isSignal(Message::SignalType::CALL_START)) {
            PayloadCallStart p;
            memcpy(&p, msg.body(), std::min((unsigned)sizeof(p), msg.size()));
            Side* s = msg.getSourceBusId() == LINE_ID_IAX_A ? &_a : &_b;
            s->callId = msg.getSourceCallId();
            s->codec = p.codec;
            s->up = true;
            _log.info("Call %s up, call ID %u, CODEC %016llX", p.localNumber,
                s->callId, (unsigned long long)p.codec);
            if (s == &_a && _appMode)
                _decA = _makeDecoder(p.codec);
            else if (s == &_a) {
                _a.out.init(&_log, &_clock);
                _a.out.setCodec(p.codec);
                _a.out.setSink([this](const Message& m) { _line->consume(m); });
            }
            else
                _dec = _makeDecoder(p.codec);
        }
        else if (msg.isSignal(Message::SignalType::CALL_END)) {
            _log.info("Call ended %u", msg.getSourceCallId());
        }
        else if (msg.getType() == Message::Type::AUDIO) {
            if (msg.getSourceBusId() == LINE_ID_IAX_B && _b.up)
                _rxB(msg);
            else if (msg.getSourceBusId() == LINE_ID_IAX_A) {
                _rxCountA++;
                if (_appMode && _decA)
                    _decode(*_decA, _a.codec, msg, _framesA);
            }
        }
    }

    // ----- Runnable2 --------------------------------------------------------

    virtual void audioRateTick(uint32_t tickMs) {
        // App mode: just listen
        if (_appMode) {
            if (_a.up && _upMs == 0)
                _upMs = _clock.time();
            return;
        }
        if (!(_a.up && _b.up))
            return;
        if (_upMs == 0) {
            _upMs = tickMs;
            _toneStartMs = _upMs + SETTLE_MS;
            _toneEndMs = _toneStartMs + _toneMs;
            _log.info("Both calls up, tone starts in %u ms", SETTLE_MS);
        }
        if (tickMs < _toneStartMs || tickMs >= _toneEndMs)
            return;

        // Two tones at 48K, phase-continuous across frames
        int16_t pcm[BLOCK_SIZE_48K];
        for (unsigned i = 0; i < BLOCK_SIZE_48K; i++, _sampleIx++) {
            double t = (double)_sampleIx / 48000.0;
            double v = TONE_AMP * sin(2.0 * M_PI * TONE_LOW_HZ * t) +
                       TONE_AMP * sin(2.0 * M_PI * TONE_HIGH_HZ * t);
            pcm[i] = (int16_t)(v * 32767.0);
        }
        _framesSentA++;
        if (_dropEvery && (_framesSentA % _dropEvery) == _dropEvery / 2) {
            _framesDroppedA++;
            return;
        }
        // Into the bus format and through the same encoder a Bridge uses
        uint8_t slin[BLOCK_SIZE_48K * 2];
        Transcoder_SLIN_48K t;
        t.encode(pcm, BLOCK_SIZE_48K, slin, sizeof(slin));
        MessageWrapper m(Message::Type::AUDIO, CODECType::IAX2_CODEC_SLIN_48K,
            sizeof(slin), slin, tickMs, tickMs);
        m.setSource(LINE_ID_TEST, 0);
        m.setDest(LINE_ID_IAX_A, _a.callId);
        _a.out.consume(m);
    }

    bool isDone() const {
        if (_answerOnly)
            return _upMs != 0 && _clock.time() > _upMs + 1000;
        if (_appMode)
            return _upMs != 0 && _clock.time() > _upMs + _appDelayMs + _appLenMs + 2000;
        return _upMs != 0 && _clock.time() > _toneEndMs + 1000;
    }

    bool bothUp() const { return _appMode ? _a.up : (_a.up && _b.up); }

    /**
     * Prints the app greeting results.
     * @returns true if the checks pass.
     */
    bool reportApp() {
        cout << "---------------------------------------------------------" << endl;
        if (_answerOnly) {
            cout << "Call answered, CODEC " << hex << (unsigned long long)_a.codec << dec << endl;
            cout << "PASS" << endl;
            return true;
        }
        cout << "App call CODEC " << hex << (unsigned long long)_a.codec << dec << endl;
        if (_framesA.empty()) {
            cout << "FAIL: no greeting audio received" << endl;
            return false;
        }
        const double rate = codecSampleRate(_a.codec);
        const int64_t startMs = (int64_t)_framesA.front().rxMs - (int64_t)_upMs;
        const unsigned lenMs = _framesA.size() * 20;
        vector<double> low;
        for (const auto& f : _framesA)
            low.push_back(goertzelDb(f.pcm.data(), f.pcm.size(), TONE_LOW_HZ, rate));
        sort(low.begin(), low.end());
        const double med = low[low.size() / 2];
        cout << "Greeting started " << startMs << " ms after the call came up (expected " 
             << _appDelayMs << "), " << _framesA.size() << " frames = " << lenMs 
             << " ms (expected " << _appLenMs << "), 1 kHz median " << med << " dBFS" << endl;
        bool ok = true;
        // Allow for the jitter of call setup on each side
        if (abs(startMs - (int64_t)_appDelayMs) > 300) {
            cout << "FAIL: start time" << endl;
            ok = false;
        }
        if (abs((int)lenMs - (int)_appLenMs) > 100) {
            cout << "FAIL: length" << endl;
            ok = false;
        }
        if (fabs(med - (-12.0)) > 1.5) {
            cout << "FAIL: level" << endl;
            ok = false;
        }
        cout << (ok ? "PASS" : "FAIL") << endl;
        return ok;
    }

    /**
     * Prints the results.
     * @returns true if the checks pass.
     */
    bool report(CODECType requested) {
        const double rate = codecSampleRate(_b.codec);
        const bool hasHigh = rate >= 48000;
        cout << "---------------------------------------------------------" << endl;
        cout << "Requested CODEC " << hex << (unsigned long long)requested
             << ", A " << (unsigned long long)_a.codec
             << ", B " << (unsigned long long)_b.codec << dec << endl;
        cout << "A sent " << _framesSentA << " frames, dropped " << _framesDroppedA << endl;

        // Measure the frames that arrived in the window
        const uint64_t winStart = _toneStartMs + MEASURE_SKIP_MS;
        const uint64_t winEnd = _toneEndMs;
        vector<double> low, high;
        unsigned gaps = 0, frames = 0;
        int64_t lastTs = -1;
        for (const auto& f : _framesB) {
            if (f.rxMs < winStart || f.rxMs >= winEnd)
                continue;
            frames++;
            if (lastTs >= 0 && (int64_t)f.ts - lastTs > 20)
                gaps += (unsigned)(((int64_t)f.ts - lastTs) / 20 - 1);
            lastTs = f.ts;
            low.push_back(goertzelDb(f.pcm.data(), f.pcm.size(), TONE_LOW_HZ, rate));
            if (hasHigh)
                high.push_back(goertzelDb(f.pcm.data(), f.pcm.size(), TONE_HIGH_HZ, rate));
        }
        const unsigned expected = (unsigned)((winEnd - winStart) / 20);
        cout << "B frames in window " << frames << " of " << expected
             << ", timestamp gaps " << gaps << endl;
        if (frames == 0) {
            cout << "FAIL: no audio received on B" << endl;
            return false;
        }
        auto median = [](vector<double> v) {
            sort(v.begin(), v.end());
            return v[v.size() / 2];
        };
        const double lowMed = median(low);
        unsigned weak = 0;
        double weakest = 0;
        for (double d : low)
            if (d < lowMed - 6.0) {
                weak++;
                weakest = std::min(weakest, d - lowMed);
            }
        if (weak)
            cout << "Weakest frame " << weakest << " dB relative to the median" << endl;
        cout << "1 kHz median " << lowMed << " dBFS (sent -12), frames >6 dB down "
             << weak << endl;
        double highMed = -200;
        if (hasHigh) {
            highMed = median(high);
            cout << "15 kHz median " << highMed << " dBFS (sent -12)" << endl;
        } else {
            cout << "15 kHz not measurable at " << rate << " Hz" << endl;
        }

        // Checks:
        bool ok = true;
        // The CODEC that was asked for
        if (_a.codec != requested || _b.codec != requested) {
            cout << "FAIL: CODEC" << endl;
            ok = false;
        }
        // Nearly every 20ms has a frame (allow 2%)
        if (frames + expected / 50 < expected || gaps > expected / 50) {
            cout << "FAIL: missing frames" << endl;
            ok = false;
        }
        // The 1 kHz tone is there and steady
        if (lowMed < -20.0 || weak > expected / 50) {
            cout << "FAIL: 1 kHz level" << endl;
            ok = false;
        }
        // 48K CODECs carry 15 kHz within 3 dB of 1 kHz
        if (hasHigh && fabs(highMed - lowMed) > 3.0) {
            cout << "FAIL: 15 kHz level" << endl;
            ok = false;
        }
        cout << (ok ? "PASS" : "FAIL") << endl;
        return ok;
    }

private:

    struct Side {
        bool up = false;
        unsigned callId = 0;
        CODECType codec = CODECType::IAX2_CODEC_UNKNOWN;
        BridgeOut out;
    };

    struct RxFrame {
        uint32_t ts;
        uint64_t rxMs;
        vector<int16_t> pcm;
    };

    std::unique_ptr<Transcoder> _makeDecoder(CODECType c) {
        switch (c) {
            case CODECType::IAX2_CODEC_G711_ULAW: return std::make_unique<Transcoder_G711_ULAW>();
            case CODECType::IAX2_CODEC_SLIN_8K: return std::make_unique<Transcoder_SLIN_8K>();
            case CODECType::IAX2_CODEC_SLIN_16K: return std::make_unique<Transcoder_SLIN_16K>();
            case CODECType::IAX2_CODEC_G722: return std::make_unique<Transcoder_G722>();
            case CODECType::IAX2_CODEC_OPUS: return std::make_unique<Transcoder_Opus>();
            case CODECType::IAX2_CODEC_SLIN_48K: return std::make_unique<Transcoder_SLIN_48K>();
            default: _log.error("No decoder for CODEC"); return nullptr;
        }
    }

    void _decode(Transcoder& dec, CODECType codec, const Message& msg, vector<RxFrame>& out) {
        RxFrame f;
        f.ts = msg.getOrigMs();
        f.rxMs = _clock.time();
        f.pcm.resize(codecBlockSize(codec));
        if (!dec.decode(msg.body(), msg.size(), f.pcm.data(), f.pcm.size()))
            _log.error("Decode failed (%u bytes)", msg.size());
        out.push_back(std::move(f));
    }

    void _rxB(const Message& msg) {
        if (_dec)
            _decode(*_dec, _b.codec, msg, _framesB);
    }

    Log& _log;
    Clock& _clock;
    LineIAX2* _line = nullptr;
    Side _a, _b;
    unsigned _dropEvery = 0;
    unsigned _toneMs = 6000;
    uint64_t _upMs = 0, _toneStartMs = 0, _toneEndMs = 0;
    uint64_t _sampleIx = 0;
    unsigned _framesSentA = 0, _framesDroppedA = 0, _rxCountA = 0;
    std::unique_ptr<Transcoder> _dec, _decA;
    vector<RxFrame> _framesB, _framesA;
    bool _appMode = false;
    bool _answerOnly = false;
    unsigned _appDelayMs = 0, _appLenMs = 0;
};

// An 8 kHz 16-bit mono WAV of a -12 dBFS 1 kHz tone
static int writeToneWav(const char* path, double seconds) {
    const uint32_t rate = 8000, samples = (uint32_t)(rate * seconds);
    FILE* f = fopen(path, "wb");
    if (!f)
        return 1;
    auto u32 = [f](uint32_t v) { fwrite(&v, 4, 1, f); };
    auto u16 = [f](uint16_t v) { fwrite(&v, 2, 1, f); };
    fwrite("RIFF", 1, 4, f); u32(36 + samples * 2); fwrite("WAVE", 1, 4, f);
    fwrite("fmt ", 1, 4, f); u32(16); u16(1); u16(1); u32(rate); u32(rate * 2); u16(2); u16(16);
    fwrite("data", 1, 4, f); u32(samples * 2);
    for (uint32_t i = 0; i < samples; i++)
        u16((uint16_t)(int16_t)(TONE_AMP * 32767.0 * sin(2.0 * M_PI * TONE_LOW_HZ * i / rate)));
    fclose(f);
    return 0;
}

int main(int argc, const char** argv) {

    if (argc >= 4 && strcmp(argv[1], "--write-tone-wav") == 0)
        return writeToneWav(argv[2], atof(argv[3]));
    if (argc < 3) {
        cerr << "Usage: call-test <target IAX URI> <codec> [dropEvery] [toneSec]" << endl;
        cerr << "       call-test <target IAX URI> app-greeting <delayMs> <greetingMs>" << endl;
        cerr << "       call-test --write-tone-wav <path> <seconds>" << endl;
        return 2;
    }
    const char* target = argv[1];
    const bool answerOnly = strcmp(argv[2], "answer") == 0;
    const bool appMode = answerOnly || strcmp(argv[2], "app-greeting") == 0;
    // Apps generally use mu-law
    const CODECType codec = appMode ? CODECType::IAX2_CODEC_G711_ULAW : parseCodec(argv[2]);
    if (codec == CODECType::IAX2_CODEC_UNKNOWN) {
        cerr << "Unknown codec " << argv[2] << endl;
        return 2;
    }
    const unsigned dropEvery = argc > 3 ? atoi(argv[3]) : 0;
    const unsigned toneSec = argc > 4 ? atoi(argv[4]) : 6;

    MTLog log;
    NullLog traceLog;
    StdClock clock;

    // Offer whatever is being tested
    setCodecEnabled(CODECType::IAX2_CODEC_G722, true);
    setCodecEnabled(CODECType::IAX2_CODEC_OPUS, true);
    setCodecEnabled(CODECType::IAX2_CODEC_SLIN_48K, true);

    TestEndpoint ep(log, clock);
    ep.setDropEvery(dropEvery);
    ep.setToneMs(toneSec * 1000);
    if (answerOnly)
        ep.setAnswerOnly();
    else if (appMode)
        ep.setAppMode(argc > 3 ? atoi(argv[3]) : 3000, argc > 4 ? atoi(argv[4]) : 1000);

    LineIAX2 lineA(log, traceLog, clock, LINE_ID_IAX_A, ep, 0, 0, 0, 0,
        LINE_ID_TEST, "radio", callSpaceA, MAX_CALLS);
    LineIAX2 lineB(log, traceLog, clock, LINE_ID_IAX_B, ep, 0, 0, 0, 0,
        LINE_ID_TEST, "radio", callSpaceB, MAX_CALLS);
    for (LineIAX2* l : { &lineA, &lineB }) {
        l->setAuthenticationRequired(false);
        l->setAuthenticationChecked(false);
    }
    ep.setLine(&lineA);
    const int localPort = getenv("CALL_TEST_PORT") ? atoi(getenv("CALL_TEST_PORT")) : 4600;
    if (lineA.open(AF_INET, localPort) != 0 || lineB.open(AF_INET, localPort + 1) != 0) {
        log.error("Unable to open IAX lines");
        return 3;
    }
    if (appMode) {
        // The app's TOKEN/CALLSIGN goes in CALLING_NAME
        const char* name = getenv("CALL_TEST_APP_NAME") ? getenv("CALL_TEST_APP_NAME") : "testtok/N0CALL";
        lineA.setCallSign(name);
        // Apps put the node they want in CALLING_NUMBER (the ASL3 dialplan
        // uses CALLERID(num)), so that is the target node here
        const IAXURIParameters tp = parseIAXURI(target);
        if (lineA.call(tp.number, target, codec) != 0) {
            log.error("Call failed to start");
            return 3;
        }
    }
    else if (lineA.call("1001", target, codec) != 0 || lineB.call("1002", target, codec) != 0) {
        log.error("Call failed to start");
        return 3;
    }

    const uint64_t startMs = clock.time();
    bool timedOut = false;
    Runnable2* tasks[] = { &lineA, &lineB, &ep };
    EventLoop::run(log, clock, 0, 0, tasks, std::size(tasks),
        [&](Log&, Clock&) {
            if (ep.isDone())
                return false;
            if (!ep.bothUp() && clock.time() > startMs + 10000) {
                timedOut = true;
                return false;
            }
            return true;
        });

    lineA.dropAllOutbound();
    lineB.dropAllOutbound();
    if (timedOut) {
        cout << "FAIL: calls did not come up" << endl;
        return 1;
    }
    if (appMode)
        return ep.reportApp() ? 0 : 1;
    return ep.report(codec) ? 0 : 1;
}
