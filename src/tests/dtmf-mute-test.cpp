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
 * The DTMF mute: DtmfMuteDetector, and what BridgeIn does with it.
 *
 *   dtmf-mute-test                  The tests
 *   dtmf-mute-test <speech.raw>     How often speech (8K, 16 bits, mono, a lot of it) is taken 
 *                                   for DTMF, as it is and as some radios would send it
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
#include "DtmfMuteDetector.h"
#include "IAX2Util.h"
#include "Message.h"

using namespace std;
using namespace kc1fsz;
using namespace kc1fsz::amp;

static int failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { \
    printf("FAIL line %d: %s: ", __LINE__, #cond); printf(__VA_ARGS__); printf("\n"); failures++; } } while (0)

static const char* DIGITS = "123A456B789C*0#D";

static double dtmf(char digit, double sec, double off = 0) {
    static const double LOW[4] = { 697, 770, 852, 941 }, HIGH[4] = { 1209, 1336, 1477, 1633 };
    const size_t k = string(DIGITS).find(digit);
    const double w = 2 * M_PI * (1 + off) * sec;
    return sin(w * LOW[k / 4]) + sin(w * HIGH[k % 4]);
}

// ===== BridgeIn ==============================================================

struct Caller {
    MTLog log;
    TestClock clock;
    BridgeIn in;
    CODECType codec;
    shared_ptr<Transcoder> enc;
    unsigned n, rate, bytes;
    uint32_t t = 0;
    // The audio that came out, by the tick it came out in, and the digits that muted it
    struct Out { uint32_t ms; vector<int16_t> pcm; };
    vector<Out> outs;
    string digits;

    Caller(CODECType c, bool mute) : codec(c), n(codecBlockSize(c)), rate(codecSampleRate(c)) {
        log.setEnabled(false);
        in.init(&log, &log, &clock);
        in.setCodec(c);
        in.setJitterBufferInitialMargin(40);
        in.setStartTime(0);
        in.setDtmfMute(mute);
        in.setDtmfMutedTap([this](char d) { digits += d; });
        in.setSink([this](const Message& m) {
            const int16_t* s = (const int16_t*)m.body();
            outs.push_back({ clock.time(), vector<int16_t>(s, s + m.size() / 2) });
        });
        switch (c) {
            case CODECType::IAX2_CODEC_G711_ULAW: enc = make_shared<Transcoder_G711_ULAW>(); bytes = n; break;
            case CODECType::IAX2_CODEC_SLIN_8K: enc = make_shared<Transcoder_SLIN_8K>(); bytes = n * 2; break;
            case CODECType::IAX2_CODEC_G726_AAL2: enc = make_shared<Transcoder_G726>(); bytes = n / 2; break;
            case CODECType::IAX2_CODEC_GSM_FULL: enc = make_shared<Transcoder_GSM>(); bytes = 33; break;
            case CODECType::IAX2_CODEC_SLIN_16K: enc = make_shared<Transcoder_SLIN_16K>(); bytes = n * 2; break;
            case CODECType::IAX2_CODEC_G722: enc = make_shared<Transcoder_G722>(); bytes = n / 2; break;
            default: enc = make_shared<Transcoder_SLIN_48K>(); bytes = n * 2; break;
        }
    }
    // Sends audio (f: of the time in seconds since the start, -1 to 1) for so many ms
    void send(unsigned ms, function<double(double)> f) {
        for (const uint32_t end = t + ms; t < end; t += 20) {
            clock.setTime(t);
            int16_t pcm[960];
            uint8_t b[2000];
            for (unsigned i = 0; i < n; i++)
                pcm[i] = (int16_t)(32767 * clamp(f(t / 1000.0 + (double)i / rate), -1.0, 1.0));
            enc->encode(pcm, n, b, bytes);
            in.consume(MessageWrapper(Message::Type::AUDIO, codec, bytes, b, t, t));
            in.audioRateTick(t);
        }
    }
    void nothing(unsigned ms) {
        for (const uint32_t end = t + ms; t < end; t += 20) {
            clock.setTime(t);
            in.audioRateTick(t);
        }
    }
    void unkey() { in.consume(MessageEmpty::signal(Message::SignalType::RADIO_UNKEY)); }
    // How loud a frequency was at its loudest (dB, in any block from a time on), and how
    // many blocks there were
    double loudest(double hz, uint32_t from = 0) const {
        double top = 1e-12;
        for (const Out& o : outs) {
            if (o.ms < from)
                continue;
            double a = 0, b = 0;
            for (size_t i = 0; i < o.pcm.size(); i++) {
                a += o.pcm[i] / 32768.0 * cos(2 * M_PI * hz * i / 48000);
                b += o.pcm[i] / 32768.0 * sin(2 * M_PI * hz * i / 48000);
            }
            top = max(top, (a * a + b * b) * 4 / (960.0 * 960.0));
        }
        return 10 * log10(top);
    }
    unsigned blocks(uint32_t from = 0) const {
        return count_if(outs.begin(), outs.end(), [from](const Out& o) { return o.ms >= from; });
    }
};

static double voice(double s) { return 0.1 * sin(2 * M_PI * 400 * s); }

static void bridgeTests() {
    struct C { const char* name; CODECType codec; };
    for (const C& c : { C { "ulaw", CODECType::IAX2_CODEC_G711_ULAW }, C { "slin8", CODECType::IAX2_CODEC_SLIN_8K },
        C { "g726", CODECType::IAX2_CODEC_G726_AAL2 }, C { "gsm", CODECType::IAX2_CODEC_GSM_FULL }, 
        C { "slin16", CODECType::IAX2_CODEC_SLIN_16K }, C { "g722", CODECType::IAX2_CODEC_G722 }, 
        C { "slin48", CODECType::IAX2_CODEC_SLIN_48K } }) {

        // Every digit, starting anywhere in a frame, held or only a blip (then nothing but zeros,
        // as from a node that mutes it late). The tones come after a pause, like someone who 
        // has let go of the microphone.
        double leak = -120;
        unsigned missed = 0, runs = 0;
        for (const unsigned toneMs : { 1000, 100, 60, 45, 35, 30 })
            for (unsigned k = 0; k < 16; k++) {
                // (GSM blurs what is as short as that: some of it is missed, or late)
                if (toneMs < 60 && c.codec == CODECType::IAX2_CODEC_GSM_FULL)
                    continue;
                Caller a(c.codec, true);
                a.send(400, voice);
                const double at = 0.5 + (k * 5 % 20) / 1000.0 + k * 0.0003, end = at + toneMs / 1000.0;
                a.send(1600, [&](double s) { return s < 0.4 ? voice(s) : s < at ? 0 : s < end ? 0.15 * dtmf(DIGITS[k], s) : 
                    s < 1.6 ? 0 : voice(s); });
                runs++;
                if (a.digits.empty())
                    missed++;
                // (the voice was heard before it, and isn't after it, in the same transmission)
                CHECK(a.loudest(400) > -25, "%s", c.name);
                CHECK(a.loudest(400, 1700) < -100, "%s %u ms: heard again too soon", c.name, toneMs);
                static const double LOW[4] = { 697, 770, 852, 941 }, HIGH[4] = { 1209, 1336, 1477, 1633 };
                Caller b(c.codec, true);
                b.send(500, [](double) { return 0.0; });
                b.send(700, [&](double s) { return s < at ? 0 : s < end ? 0.15 * dtmf(DIGITS[k], s) : 0; });
                const double l = max(b.loudest(LOW[k / 4]), b.loudest(HIGH[k % 4]));
                if (l > -60)
                    printf("  %s: %u ms of %c is heard at %.0f dB\n", c.name, toneMs, DIGITS[k], l);
                leak = max(leak, l);
                // The next transmission is heard
                a.unkey();
                a.nothing(k % 2 ? 60 : 1000);
                const uint32_t next = a.t;
                a.send(500, voice);
                a.unkey();
                a.nothing(200);
                // (after a digit GSM carries a steady tone badly, also with no mute)
                CHECK(a.loudest(400, next) > (c.codec == CODECType::IAX2_CODEC_GSM_FULL ? -60 : -25), "%s: the next transmission, %u ms %c, %.0f dB, %s", c.name, toneMs, DIGITS[k], a.loudest(400, next), a.digits.c_str());
                CHECK(a.blocks(next) == 25, "%s: %u blocks", c.name, a.blocks(next));
            }
        printf("%-7s %u digits, %u missed, the most that is heard of a tone: %.0f dB\n", c.name, runs, missed, leak);
        CHECK(missed == 0 && leak < -60, "%s", c.name);
    }

    // Off (the default): all of it is heard, and nothing is held. On, with no DTMF: the same 
    // audio, 60 ms later.
    {
        Caller off(CODECType::IAX2_CODEC_SLIN_16K, false), on(CODECType::IAX2_CODEC_SLIN_16K, true);
        for (Caller* c : { &off, &on }) {
            for (int i = 0; i < 3; i++) {
                c->send(700, voice);
                c->unkey();
                c->nothing(500);
            }
        }
        CHECK(off.outs.size() == 105 && on.outs.size() == 105, "%zu %zu", off.outs.size(), on.outs.size());
        for (size_t i = 0; i < min(off.outs.size(), on.outs.size()); i++)
            if (on.outs[i].pcm != off.outs[i].pcm || on.outs[i].ms != off.outs[i].ms + 60) {
                CHECK(false, "block %zu: at %u and %u", i, off.outs[i].ms, on.outs[i].ms);
                break;
            }
        Caller tone(CODECType::IAX2_CODEC_SLIN_16K, false);
        tone.send(500, [](double s) { return 0.15 * dtmf('5', s); });
        CHECK(tone.loudest(770) > -20 && tone.digits.empty(), "off");
    }

    // With no unkey: a short gap doesn't end it, half a second does
    {
        Caller a(CODECType::IAX2_CODEC_G711_ULAW, true);
        a.send(300, [](double s) { return 0.15 * dtmf('5', s); });
        a.nothing(300);
        a.send(300, voice);
        CHECK(a.digits == "5" && a.outs.empty(), "%s, %zu blocks", a.digits.c_str(), a.outs.size());
        a.nothing(800);
        a.send(300, voice);
        CHECK(a.loudest(400) > -25, "after a pause");
    }

    // A digit that comes as data: only if the caller is transmitting
    {
        Caller a(CODECType::IAX2_CODEC_G711_ULAW, true);
        a.in.dtmfPressed('7');
        a.send(300, voice);
        CHECK(a.digits.empty() && !a.outs.empty(), "before it transmits");
        a.in.dtmfPressed('7');
        const size_t n = a.outs.size();
        a.send(300, voice);
        CHECK(a.digits == "7" && a.outs.size() == n, "while it transmits");
        a.unkey();
        a.nothing(400);
        a.in.dtmfPressed('8');
        a.send(300, voice);
        CHECK(a.digits == "7" && a.outs.size() > n, "after it");
        Caller off(CODECType::IAX2_CODEC_G711_ULAW, false);
        off.send(300, voice);
        off.in.dtmfPressed('7');
        off.send(300, voice);
        CHECK(off.digits.empty() && off.outs.size() > 20, "off");
    }
}

// ===== The detector ==========================================================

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

static const vector<string> RADIOS = { "as it is", "radio", "no de-emphasis", "overdriven", "narrow", "cut off" };

// (300 to 3000 Hz or 400 to 2400, with the level evened out as a compressor does, 
// or, for the last one, cut off suddenly once a second)
static vector<int16_t> radio(const int16_t* in, size_t n, unsigned kind) {
    vector<int16_t> out(in, in + n);
    if (kind == 0)
        return out;
    if (kind == 5) {
        for (size_t i = 0; i < n; i++)
            if (i % 8000 >= 5600 + (i / 8000 * 37) % 1600)
                out[i] = 0;
        return out;
    }
    const double lo = kind == 4 ? 400 : 300, hi = kind == 4 ? 2400 : 3000;
    Biquad f[4] = { { true, lo, .54 }, { true, lo, 1.31 }, { false, hi, .54 }, { false, hi, 1.31 } };
    double env = 0.05, last = 0;
    for (size_t i = 0; i < n; i++) {
        double s = in[i] / 32768.0;
        if (kind == 2 || kind == 3) {
            const double d = 2 * (s - 0.9 * last);
            last = s;
            s = d;
        }
        for (Biquad& b : f)
            s = b.run(s);
        env = max(abs(s), env * 0.9995);
        s = s / max(env, 0.02) * (kind == 3 ? 1.2 : 0.4);
        if (kind == 3)
            s = clamp(s, -0.35, 0.35);
        out[i] = (int16_t)(clamp(s, -1.0, 1.0) * 32767);
    }
    return out;
}

static vector<double> hear(const vector<int16_t>& a) {
    DtmfMuteDetector d;
    vector<double> at;
    for (size_t i = 0; i + 40 <= a.size(); i += 40)
        // (one mute a second at most)
        if (d.process(&a[i]) && (at.empty() || i / 8000.0 > at.back() + 1))
            at.push_back(i / 8000.0);
    return at;
}

static int speech(const char* path) {
    FILE* f = fopen(path, "rb");
    if (!f) {
        printf("Can't read %s\n", path);
        return 1;
    }
    vector<int16_t> a;
    fseek(f, 0, SEEK_END);
    a.resize(ftell(f) / 2);
    rewind(f);
    a.resize(fread(a.data(), 2, a.size(), f));
    fclose(f);
    printf("%.2f hours of speech\n", a.size() / 8000.0 / 3600);
    vector<vector<double>> r(RADIOS.size() * 2);
    vector<thread> threads;
    for (unsigned i = 0; i < r.size(); i++)
        threads.emplace_back([&, i]() {
            const size_t half = a.size() / 2;
            r[i] = hear(radio(a.data() + (i % 2) * half, half, i / 2));
        });
    for (thread& t : threads)
        t.join();
    for (unsigned i = 0; i < RADIOS.size(); i++) {
        printf("%-16s taken for DTMF %zu times", RADIOS[i].c_str(), r[i * 2].size() + r[i * 2 + 1].size());
        for (unsigned h = 0; h < 2; h++)
            for (const double t : r[i * 2 + h])
                printf("  at %.2f s", t + h * (a.size() / 2) / 8000.0);
        printf("\n");
    }
    return 0;
}

static void detectorTests() {
    mt19937 rnd(1);
    normal_distribution<double> g(0, 1);
    struct T { const char* name; double snr, highDb, off; unsigned kind; double withinMs; };
    for (const T& c : { T { "clean", 40, 0, 0, 0, 60 }, { "15 dB of noise", 15, 0, 0, 0, 60 }, { "8 dB of noise", 8, 0, 0, 0, 120 },
        { "high tone +8 dB", 30, 8, 0, 0, 60 }, { "low tone +9 dB", 30, -9, 0, 0, 60 }, { "1.5% high", 30, 0, 0.015, 0, 60 }, 
        { "1.5% low", 30, 0, -0.015, 0, 60 }, { "radio", 25, 0, 0, 1, 60 }, { "no de-emphasis", 25, 0, 0, 2, 60 }, 
        { "narrow", 25, 0, 0, 4, 60 } }) {
        double worst = 0;
        unsigned inTime = 0;
        for (unsigned k = 0; k < 320; k++) {
            static const double LOW[4] = { 697, 770, 852, 941 }, HIGH[4] = { 1209, 1336, 1477, 1633 };
            const size_t start = 1600 + rnd() % 160;
            const double h = pow(10, max(-c.highDb, 0.0) / -20), l = pow(10, max(c.highDb, 0.0) / -20);
            const double p = rnd() % 100, q = rnd() % 100, w = 2 * M_PI * (1 + c.off) / 8000;
            vector<int16_t> a(4800);
            for (size_t i = 0; i < a.size(); i++)
                a[i] = (int16_t)(4000 * ((i < start ? 0 : l * sin(w * LOW[k / 4 % 4] * i + p) + h * sin(w * HIGH[k % 4] * i + q)) + 
                    pow(10, -c.snr / 20) * sqrt((l * l + h * h) / 2) * g(rnd)));
            const vector<double> at = hear(radio(a.data(), a.size(), c.kind));
            const double ms = at.empty() ? 9999 : at[0] * 1000 + 5 - start / 8.0;
            worst = max(worst, ms);
            inTime += ms <= 60;
            CHECK(at.empty() || at[0] * 8000 > start, "%s: before it started", c.name);
        }
        printf("%-16s heard after %.0f ms at the most, %.1f%% within 60 ms\n", c.name, worst, inTime / 3.2);
        // (noise can make one late now and then)
        CHECK(worst <= 120 && (c.withinMs > 60 || inTime >= 314), "%s", c.name);
    }

    // Not DTMF: noise, one tone, two others (a courtesy tone, ringing, a busy tone), and
    // chords of harmonics that slide, as a voice has
    vector<vector<int16_t>> no(8, vector<int16_t>(400000));
    for (size_t i = 0; i < no[0].size(); i++) {
        const double w = 2 * M_PI * i / 8000;
        no[0][i] = (int16_t)clamp(4000 * g(rnd), -32767.0, 32767.0);
        no[1][i] = (int16_t)(8000 * sin(w * 697));
        no[2][i] = i % 8000 < 1600 ? (int16_t)(6000 * (sin(w * 660) + sin(w * 880))) : 0;
        no[3][i] = i % 8000 < 1600 ? (int16_t)(6000 * (sin(w * 440) + sin(w * 480))) : 0;
        no[4][i] = i % 8000 < 4000 ? (int16_t)(6000 * (sin(w * 480) + sin(w * 620))) : 0;
        no[5][i] = i % 1600 < 800 ? (int16_t)(8000 * sin(w * 1000)) : 0;
        const double f = 90 + 160.0 * i / no[0].size();
        double v = 0, u = 0;
        for (int h = 1; h < 14; h++) {
            v += 2000 * sin(w * f * h);
            u += 6000 / h * sin(w * (150 + 20 * sin(w / 2)) * h);
        }
        no[6][i] = (int16_t)clamp(v, -32767.0, 32767.0);
        no[7][i] = (int16_t)clamp(u, -32767.0, 32767.0);
    }
    for (unsigned i = 0; i < no.size(); i++)
        CHECK(hear(no[i]).empty(), "sound %u was taken for DTMF", i);
}

int main(int argc, const char** argv) {
    if (argc > 1)
        return speech(argv[1]);
    detectorTests();
    bridgeTests();
    printf(failures ? "%d failed\n" : "DTMF mute tests passed\n", failures);
    return failures ? 1 : 0;
}
