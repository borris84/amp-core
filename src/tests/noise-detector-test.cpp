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
 * The noise mute: NoiseDetector, and what BridgeIn does with it.
 *
 *   noise-detector-test                  The tests
 *   noise-detector-test <speech.raw>...  How often speech (8K, 16 bits, mono) is taken for noise,
 *                                        in transmissions of 20 s, as it is and with noise behind it
 */
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <memory>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include <kc1fsz-tools/linux/MTLog.h>

#include "TestClock.h"
#include "BridgeIn.h"
#include "NoiseDetector.h"
#include "IAX2Util.h"
#include "Message.h"

using namespace std;
using namespace kc1fsz;
using namespace kc1fsz::amp;

using Kind = NoiseDetector::Kind;
using Audio = vector<int16_t>;

static int failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { \
    printf("FAIL line %d: %s: ", __LINE__, #cond); printf(__VA_ARGS__); printf("\n"); failures++; } } while (0)

struct Biquad {
    double b0, b1, b2, a1, a2, x1 = 0, x2 = 0, y1 = 0, y2 = 0;
    Biquad(bool high, double hz, double q) {
        const double w = 2 * M_PI * hz / 8000, c = cos(w), al = sin(w) / (2 * q), a0 = 1 + al, 
            k = high ? (1 + c) / 2 : (1 - c) / 2;
        b0 = b2 = k / a0; b1 = (high ? -2 : 2) * k / a0; a1 = -2 * c / a0; a2 = (1 - al) / a0;
    }
    double run(double x) {
        const double y = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
        x2 = x1; x1 = x; y2 = y1; y1 = y;
        return y;
    }
};
// 24 dB an octave under and over a radio's audio
struct RadioFilter {
    Biquad f[4];
    RadioFilter(double lo, double hi) : f { { true, lo, .54 }, { true, lo, 1.31 }, { false, hi, .54 }, { false, hi, 1.31 } } { }
    double run(double x) { for (Biquad& b : f) x = b.run(x); return x; }
};

static mt19937 rnd(1);
static normal_distribution<double> gauss(0, 1);

// Makes audio at a level (RMS) from a function of the time, through a radio's filters if lo > 0
static Audio make(double sec, double db, function<double(double)> f, double lo = 0, double hi = 0) {
    vector<double> x((size_t)(sec * 8000));
    RadioFilter radio(max(lo, 1.0), max(hi, 1.0));
    double power = 0;
    for (size_t i = 0; i < x.size(); i++) {
        x[i] = f(i / 8000.0);
        if (lo > 0)
            x[i] = radio.run(x[i]);
        power += x[i] * x[i];
    }
    const double g = pow(10, db / 20) / sqrt(power / x.size());
    Audio a;
    for (const double v : x)
        a.push_back((int16_t)(32767 * clamp(v * g, -1.0, 1.0)));
    return a;
}
static double white(double) { return gauss(rnd); }
static double buzz(double t, double mains) {
    double x = 0;
    for (int h = 1; h * mains < 3900; h++)
        x += sin(2 * M_PI * mains * h * t + h * h) / h;
    return x;
}
// Not a voice, but it goes up and down like one: harmonics that slide, in syllables
static double syllables(double t) {
    double x = 0;
    for (int h = 1; h < 20; h++)
        x += sin(2 * M_PI * h * (130 * t + 4 * sin(5 * t))) * (1 + sin(h * 0.7 + 9 * t)) / h;
    return x * pow(max(0.0, sin(2 * M_PI * 2.2 * t)), 2);
}
static Audio operator+(Audio a, const Audio& b) { a.insert(a.end(), b.begin(), b.end()); return a; }

// When it is taken for noise (ms, -1: it isn't), and what for
static int heard(const Audio& a, Kind* kind = nullptr, unsigned periodMs = 2000) {
    NoiseDetector d;
    d.setLimits(periodMs, -36);
    for (size_t i = 0; i + 160 <= a.size(); i += 160)
        if (const Kind k = d.process(&a[i]); k != Kind::NONE) {
            if (kind)
                *kind = k;
            return i / 8 + 20;
        }
    return -1;
}

static void detectorTests() {
    struct T { const char* name; Audio audio; Kind kind; int withinMs; };
    auto wobble = [](double t) { return white(t) * pow(10, 2 * sin(2 * M_PI * 1.3 * t) / 20); };
    auto spark = [](double t) { return (fmod(t * 120, 1) < 0.15 ? 1 : 0.05) * white(t); };
    auto hum = [](double t) { return sin(2 * M_PI * 60 * t) + 0.5 * sin(2 * M_PI * 120 * t) + 
        0.3 * sin(2 * M_PI * 180 * t) + 0.2 * sin(2 * M_PI * 300 * t) + 0.3 * white(t); };
    const T noise[] = {
        { "open squelch, no filters", make(20, -15, white), Kind::HASH, 2200 },
        { "open squelch, 300-3000", make(20, -20, white, 300, 3000), Kind::HASH, 2200 },
        { "open squelch, 400-2400", make(20, -30, white, 400, 2400), Kind::HASH, 2200 },
        { "it goes up and down 4 dB", make(20, -20, wobble, 300, 3000), Kind::HASH, 4000 },
        { "sparks", make(20, -20, spark, 300, 3000), Kind::HASH, 4000 },
        { "60 Hz buzz", make(20, -20, [](double t) { return buzz(t, 60.02) + 0.05 * white(t); }), Kind::BUZZ, 2200 },
        { "60 Hz buzz, 300-3000", make(20, -20, [](double t) { return buzz(t, 59.97) + 0.05 * white(t); }, 300, 3000), Kind::BUZZ, 2200 },
        { "50 Hz buzz", make(20, -20, [](double t) { return buzz(t, 49.95) + 0.05 * white(t); }), Kind::BUZZ, 2200 },
        { "50 Hz buzz, 300-3000", make(20, -20, [](double t) { return buzz(t, 50.04) + 0.05 * white(t); }, 300, 3000), Kind::BUZZ, 2200 },
        { "hum and noise", make(20, -20, hum), Kind::BUZZ, 2200 },
        // (in the end, when it's all that there is)
        { "a voice, then noise", make(6, -20, syllables) + make(14, -20, white, 300, 3000), Kind::HASH, 11500 },
    };
    for (const T& t : noise) {
        Kind kind = Kind::NONE;
        const int ms = heard(t.audio, &kind);
        printf("%-26s %s after %d ms\n", t.name, kind == Kind::BUZZ ? "buzz " : kind == Kind::HASH ? "noise" : "-", ms);
        CHECK(ms >= 2000 && ms <= t.withinMs && kind == t.kind, "%s", t.name);
    }
    CHECK(heard(noise[1].audio, nullptr, 5000) >= 5000 && heard(noise[1].audio, nullptr, 5000) < 5300, "5 s");
    CHECK(heard(noise[10].audio) >= 6000 + 5000 - 200, "a voice, then noise: too soon");

    // These aren't
    const T ok[] = {
        { "a voice", make(20, -20, syllables), Kind::NONE, 0 },
        { "a voice, with hum behind it", make(20, -20, [&](double t) { return syllables(t) + 0.05 * hum(t); }), Kind::NONE, 0 },
        { "a voice, with noise behind it", make(20, -20, [](double t) { return syllables(t) + 0.15 * white(t); }), Kind::NONE, 0 },
        { "a voice, and a pause of 4 s with noise", make(6, -20, syllables) + make(4, -22, white) + make(6, -20, syllables), Kind::NONE, 0 },
        { "a voice, and a quiet background", make(6, -20, syllables) + make(14, -32, white), Kind::NONE, 0 },
        { "a quiet background", make(20, -45, white), Kind::NONE, 0 },
        { "a quiet hum", make(20, -42, hum), Kind::NONE, 0 },
        { "nothing at all", Audio(160000), Kind::NONE, 0 },
        { "1000 Hz", make(20, -10, [](double t) { return sin(2 * M_PI * 1000 * t); }), Kind::NONE, 0 },
        { "ringing", make(20, -20, [](double t) { return sin(2 * M_PI * 440 * t) + sin(2 * M_PI * 480 * t); }), Kind::NONE, 0 },
        { "a chord", make(20, -20, [](double t) { return sin(2 * M_PI * 262 * t) + sin(2 * M_PI * 330 * t) + sin(2 * M_PI * 392 * t); }), Kind::NONE, 0 },
        { "bursts of noise", make(20, -20, [](double t) { return fmod(t, 1.5) < 1 ? white(t) : 0; }), Kind::NONE, 0 },
    };
    for (const T& t : ok)
        CHECK(heard(t.audio) == -1, "%s, after %d ms", t.name, heard(t.audio));
}

// ===== BridgeIn ==============================================================

static void bridgeTests() {
    struct C { const char* name; CODECType codec; shared_ptr<Transcoder> enc; unsigned n, bytes; };
    const C codecs[] = { 
        { "ulaw", CODECType::IAX2_CODEC_G711_ULAW, make_shared<Transcoder_G711_ULAW>(), 160, 160 },
        { "g726", CODECType::IAX2_CODEC_G726_AAL2, make_shared<Transcoder_G726>(), 160, 80 }, 
        { "gsm", CODECType::IAX2_CODEC_GSM_FULL, make_shared<Transcoder_GSM>(), 160, 33 },
        { "slin8", CODECType::IAX2_CODEC_SLIN_8K, make_shared<Transcoder_SLIN_8K>(), 160, 320 } };
    const Audio hash = make(6, -20, white, 300, 3000), hum = make(6, -20, [](double t) { return buzz(t, 60); }, 300, 3000), 
        voice = make(6, -20, syllables);
    for (const C& c : codecs) {
        MTLog log;
        log.setEnabled(false);
        TestClock clock;
        BridgeIn in;
        in.init(&log, &log, &clock);
        in.setCodec(c.codec);
        in.setJitterBufferInitialMargin(40);
        in.setStartTime(0);
        in.setNoiseMute(2000, -36, 3000);
        vector<Kind> kinds;
        in.setNoiseMutedTap([&](Kind k) { kinds.push_back(k); });
        unsigned blocks = 0;
        in.setSink([&](const Message&) { blocks++; });
        uint32_t t = 0;
        auto nothing = [&](unsigned ms) {
            for (const uint32_t end = t + ms; t < end; t += 20) {
                clock.setTime(t);
                in.audioRateTick(t);
            }
        };
        // Sends it, unkeys, and tells how many blocks were heard
        auto send = [&](const Audio& a, unsigned ms) {
            blocks = 0;
            uint8_t b[2000];
            for (unsigned i = 0; i < ms / 20; i++, t += 20) {
                clock.setTime(t);
                c.enc->encode(&a[i * 160], 160, b, c.bytes);
                in.consume(MessageWrapper(Message::Type::AUDIO, c.codec, c.bytes, b, t, t));
                in.audioRateTick(t);
            }
            in.consume(MessageEmpty::signal(Message::SignalType::RADIO_UNKEY));
            nothing(200);
            return blocks;
        };
        unsigned n = send(hash, 5000);
        CHECK(n >= 95 && n <= 115 && kinds == vector<Kind> { Kind::HASH }, "%s: %u blocks of noise", c.name, n);
        CHECK(in.noiseClip().size() == 3 * 48000, "%s: clip of %zu", c.name, in.noiseClip().size());
        n = send(voice, 5000);
        CHECK(n == 250 && kinds.size() == 1, "%s: %u blocks of a voice", c.name, n);
        n = send(hum, 5000);
        CHECK(n >= 95 && n <= 115 && kinds.size() == 2 && kinds[1] == Kind::BUZZ, "%s: %u blocks of buzz", c.name, n);
        // Too short
        n = send(hash, 1500);
        CHECK(n == 75 && kinds.size() == 2, "%s: %u blocks of short noise", c.name, n);
        in.setNoiseMute(0, 0, 0);
        n = send(hash, 5000);
        CHECK(n == 250 && kinds.size() == 2, "%s: off, %u blocks", c.name, n);
    }
}

// ===== Speech ================================================================

static int speech(int argc, const char** argv) {
    Audio a;
    for (int i = 1; i < argc; i++) {
        FILE* f = fopen(argv[i], "rb");
        if (!f) {
            printf("Can't read %s\n", argv[i]);
            return 1;
        }
        fseek(f, 0, SEEK_END);
        const size_t old = a.size(), n = ftell(f) / 2;
        rewind(f);
        a.resize(old + n);
        a.resize(old + fread(&a[old], 2, n, f));
        fclose(f);
    }
    struct K { const char* name; bool radio; double snr; };
    const K kinds[] = { { "as it is", false, 0 }, { "radio", true, 100 }, { "radio, 20 dB over noise", true, 20 }, 
        { "radio, 10 dB over noise", true, 10 }, { "radio, 5 dB over noise", true, 5 }, { "radio, 0 dB over noise", true, 0 } };
    const unsigned PARTS = 2;
    const size_t TX = 8000 * 20, part = a.size() / PARTS / TX * TX;
    vector<unsigned> muted(size(kinds) * PARTS);
    vector<thread> threads;
    for (unsigned j = 0; j < muted.size(); j++)
        threads.emplace_back([&, j]() {
            const K& k = kinds[j / PARTS];
            const int16_t* in = a.data() + (j % PARTS) * part;
            mt19937 r(j);
            normal_distribution<double> g(0, 1);
            RadioFilter voice(300, 3000), noise(300, 3000);
            // The level of the speech as it is evened out below is about -20 dB, and noise loses 
            // 2 dB in the filter
            const double level = 0.125 * pow(10, -k.snr / 20);
            double env = 0.05;
            NoiseDetector d;
            d.setLimits(2000, -36);
            for (size_t i = 0, done = SIZE_MAX; i < part; i += 160) {
                if (i % TX == 0)
                    d.reset();
                int16_t b[160];
                for (unsigned n = 0; n < 160; n++) {
                    double s = in[i + n] / 32768.0;
                    if (k.radio) {
                        s = voice.run(s);
                        env = max(abs(s), env * 0.9995);
                        s = s / max(env, 0.02) * 0.35 + level * noise.run(g(r));
                    }
                    b[n] = (int16_t)(32767 * clamp(s, -1.0, 1.0));
                }
                if (d.process(b) != Kind::NONE && done != i / TX) {
                    done = i / TX;
                    muted[j]++;
                }
            }
        });
    for (thread& t : threads)
        t.join();
    printf("%.1f hours of speech, %zu transmissions\n", a.size() / 8000.0 / 3600, part * PARTS / TX);
    for (unsigned i = 0; i < size(kinds); i++)
        printf("%-26s %u muted\n", kinds[i].name, muted[i * 2] + muted[i * 2 + 1]);
    return 0;
}

int main(int argc, const char** argv) {
    if (argc > 1)
        return speech(argc, argv);
    detectorTests();
    bridgeTests();
    printf(failures ? "%d failed\n" : "Noise detector tests passed\n", failures);
    return failures ? 1 : 0;
}
