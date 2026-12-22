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
 * Tests for the CTCSS (PL tone) and DCS detectors: every standard tone and
 * code, with voice and noise on top, and the things that must not be taken
 * for them (voice alone, hum, noise).
 */
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <random>
#include <vector>

#include "amp/Ampersand.h"
#include "PCM16Frame.h"
#include "SubAudibleDetector.h"

using namespace std;
using namespace kc1fsz;
using namespace kc1fsz::amp;

#define CHECK(cond) do { if (!(cond)) { \
    cout << "FAILED line " << __LINE__ << ": " #cond << endl; exit(1); } } while (0)

static const double PI = 3.14159265358979323846;
static const double RATE = 48000.0;
static mt19937 rng(12345);

static double db2amp(double db) { return pow(10.0, db / 20.0); }

// Something like a voice: harmonics of a pitch that wanders, with the loudness 
// going up and down about 3 times a second like syllables
static vector<double> voice(unsigned n, double peakDb, double f0 = 0, double wander = 6.0) {
    uniform_real_distribution<double> u(0, 1);
    if (f0 == 0)
        f0 = 90 + 80 * u(rng);
    const double ph = 2 * PI * u(rng);
    vector<double> x(n);
    double phase = 0;
    double peak = 1e-9;
    for (unsigned i = 0; i < n; i++) {
        const double t = i / RATE;
        const double f = f0 + wander * sin(2 * PI * 0.7 * t + ph) + 3.0 * sin(2 * PI * 5.3 * t);
        phase += 2 * PI * f / RATE;
        double v = 0;
        for (int h = 1; h <= 20; h++)
            v += sin(h * phase) / h;
        v *= 0.3 + 0.7 * fabs(sin(2 * PI * 1.5 * t + ph));
        x[i] = v;
        peak = max(peak, fabs(v));
    }
    const double g = db2amp(peakDb) / peak;
    for (auto& v : x) v *= g;
    return x;
}

static vector<double> noise(unsigned n, double rmsDb) {
    normal_distribution<double> d(0, db2amp(rmsDb));
    vector<double> x(n);
    for (auto& v : x) v = d(rng);
    return x;
}

static void add(vector<double>& a, const vector<double>& b) {
    for (unsigned i = 0; i < a.size(); i++) a[i] += b[i];
}

static vector<double> sine(unsigned n, double hz, double peakDb, double phase = 0.3) {
    vector<double> x(n);
    for (unsigned i = 0; i < n; i++)
        x[i] = db2amp(peakDb) * sin(2 * PI * hz * i / RATE + phase);
    return x;
}

// A simple high-pass (what a transmitter does to the voice below 300 Hz)
static vector<double> highpass(const vector<double>& x, double hz) {
    vector<double> y(x.size());
    double lp1 = 0, lp2 = 0;
    const double a = 1.0 - exp(-2 * PI * hz / RATE);
    for (unsigned i = 0; i < x.size(); i++) {
        lp1 += a * (x[i] - lp1);
        lp2 += a * (lp1 - lp2);
        y[i] = x[i] - lp2;
    }
    return y;
}

static vector<PCM16Frame> toFrames(const vector<double>& x) {
    vector<PCM16Frame> frames;
    for (unsigned j = 0; j + BLOCK_SIZE_48K <= x.size(); j += BLOCK_SIZE_48K) {
        int16_t b[BLOCK_SIZE_48K];
        for (unsigned i = 0; i < BLOCK_SIZE_48K; i++)
            b[i] = (int16_t)lrint(max(-1.0, min(1.0, x[j + i])) * 32767.0);
        frames.push_back(PCM16Frame(b, BLOCK_SIZE_48K));
    }
    return frames;
}

// What the parrot does: leave off the first and last 300 ms
static vector<float> prepare(const vector<double>& x) {
    auto frames = toFrames(x);
    return SubAudibleDetector::decimate(frames, 15, frames.size() - 15);
}

// ----- DCS signal -------------------------------------------------------------

// The data at 134.4 bit/s through a gentle low-pass, like the transmitter makes it
static vector<double> dcs(unsigned n, unsigned code, bool invert, double levelDb, 
    double rateError = 0, double startBit = 0) {
    const uint32_t w = SubAudibleDetector::dcsWord(code);
    vector<double> x(n);
    const double bitSamples = RATE / (134.4 * (1.0 + rateError));
    double lp = 0;
    const double a = 1.0 - exp(-2 * PI * 250.0 / RATE);
    for (unsigned i = 0; i < n; i++) {
        const unsigned bit = (unsigned)floor(i / bitSamples + startBit) % 23;
        double level = ((w >> bit) & 1) ? 1.0 : -1.0;
        if (invert) level = -level;
        lp += a * (level - lp);
        x[i] = db2amp(levelDb) * lp;
    }
    return x;
}

static bool sameAir(unsigned sentCode, bool sentInv, unsigned gotCode, bool gotInv) {
    const uint32_t M = (1u << 23) - 1;
    uint32_t s = SubAudibleDetector::dcsWord(sentCode) ^ (sentInv ? M : 0);
    uint32_t g = SubAudibleDetector::dcsWord(gotCode) ^ (gotInv ? M : 0);
    for (unsigned k = 0; k < 23; k++)
        if ((((g << k) | (g >> (23 - k))) & M) == s)
            return true;
    return false;
}

int main(int, const char**) {

    CHECK(SubAudibleDetector::CTCSS_TONE_COUNT == 50);
    CHECK(sizeof(SubAudibleDetector::DCS_CODES) / sizeof(uint16_t) == 83);

    // The code words are what the DCS standard says (checked against published values)
    CHECK(SubAudibleDetector::dcsWord(0023) == 0x763813);
    CHECK(sameAir(0023, true, 0047, false));

    const unsigned N = 4 * 48000;

    // ---- CTCSS: every tone, under voice and noise
    {
        double maxErr = 0;
        for (unsigned t = 0; t < SubAudibleDetector::CTCSS_TONE_COUNT; t++) {
            const float hz = SubAudibleDetector::CTCSS_TONES[t];
            vector<double> x = voice(N, -20);
            add(x, noise(N, -45));
            add(x, sine(N, hz, -25));
            auto r = SubAudibleDetector::detectCtcss(prepare(x));
            if (!r.found || r.toneHz != hz) {
                cout << "missed " << hz << " Hz, got " << (r.found ? r.toneHz : 0) << endl;
                CHECK(false);
            }
            maxErr = max(maxErr, (double)fabs(r.levelDb + 25.0));
            CHECK(fabs(r.measuredHz - hz) < 0.3);
        }
        cout << "CTCSS: all 50 tones found under voice; worst level error " << maxErr << " dB" << endl;
        CHECK(maxErr < 1.5);
    }

    // ---- CTCSS: a tone a little off is the nearest standard one, one that is not 
    // near any is not a PL tone
    {
        vector<double> x = voice(N, -20);
        add(x, sine(N, 100.4, -20));
        auto r = SubAudibleDetector::detectCtcss(prepare(x));
        CHECK(r.found && r.toneHz == 100.0f);
        x = voice(N, -20);
        add(x, sine(N, 99.6, -20));
        r = SubAudibleDetector::detectCtcss(prepare(x));
        CHECK(r.found && r.toneHz == 100.0f);
        x = voice(N, -20);
        add(x, sine(N, 101.8, -20));
        r = SubAudibleDetector::detectCtcss(prepare(x));
        if (r.found) cout << "101.8 Hz reported as " << r.toneHz << " (measured " << r.measuredHz << ", " << r.levelDb << " dB)" << endl;
        CHECK(!r.found);
    }

    // ---- CTCSS: levels, lengths and when it is there
    {
        // (a tone has to be within about 10 dB of the voice peak to be seen under it)
        for (double level : { -6.0, -12.0, -30.0 }) {
            vector<double> x = voice(N, -20);
            add(x, sine(N, 141.3, level));
            auto r = SubAudibleDetector::detectCtcss(prepare(x));
            CHECK(r.found && r.toneHz == 141.3f && fabs(r.levelDb - level) < 1.5);
        }
        // A quiet tone with nothing else is found
        auto r0 = SubAudibleDetector::detectCtcss(prepare(sine(N, 141.3, -45)));
        CHECK(r0.found && r0.toneHz == 141.3f && fabs(r0.levelDb + 45) < 1.0);
        // A tone and nothing else
        auto r = SubAudibleDetector::detectCtcss(prepare(sine(N, 192.8, -15)));
        CHECK(r.found && r.toneHz == 192.8f);
        // Too quiet to matter
        vector<double> x = voice(N, -20);
        add(x, sine(N, 141.3, -65));
        CHECK(!SubAudibleDetector::detectCtcss(prepare(x)).found);
        // A short recording (2 s, 1.4 s once the ends are left off)
        x = voice(96000, -20);
        add(x, sine(96000, 88.5, -22));
        r = SubAudibleDetector::detectCtcss(prepare(x));
        CHECK(r.found && r.toneHz == 88.5f);
        // On for the last 60% of a long recording, and only the last 15%
        for (double from : { 0.4, 0.85 }) {
            const unsigned n = 10 * 48000;
            x = voice(n, -20);
            vector<double> t = sine(n, 110.9, -20);
            for (unsigned i = 0; i < (unsigned)(from * n); i++) t[i] = 0;
            add(x, t);
            r = SubAudibleDetector::detectCtcss(prepare(x));
            cout << "tone from " << from * 100 << "% on: " << (r.found ? "found" : "not found") << endl;
            CHECK(r.found == (from < 0.5));
        }
    }

    // ---- CTCSS: things that must not be taken for a PL tone
    {
        // Voice by itself, with many different pitches
        unsigned falsePos = 0;
        for (int i = 0; i < 60; i++) {
            vector<double> x = voice(N, -15 - (i % 10));
            add(x, noise(N, -50));
            if (SubAudibleDetector::detectCtcss(prepare(x)).found)
                falsePos++;
        }
        cout << "CTCSS false alarms on 60 voice recordings: " << falsePos << endl;
        CHECK(falsePos == 0);
        // A voice that holds one note for the whole recording, the way a person 
        // does (the pitch still drifts a few Hz). A computer voice that sits on 
        // exactly one pitch can't be told from a tone.
        for (double f0 : { 100.0, 118.8, 146.2, 123.0 }) {
            vector<double> x = voice(N, -15, f0, 3.0);
            CHECK(!SubAudibleDetector::detectCtcss(prepare(x)).found);
        }
        // Silence and noise
        CHECK(!SubAudibleDetector::detectCtcss(prepare(vector<double>(N, 0.0))).found);
        CHECK(!SubAudibleDetector::detectCtcss(prepare(noise(N, -30))).found);
        // Mains hum (60 Hz and harmonics, 120 Hz is next to 118.8; 180 Hz is 
        // the standard 179.9)
        vector<double> hum = sine(N, 60, -25);
        add(hum, sine(N, 120, -28));
        add(hum, sine(N, 180, -25, 1.0));
        add(hum, voice(N, -20));
        CHECK(!SubAudibleDetector::detectCtcss(prepare(hum)).found);
        // The same on 50 Hz mains (250 Hz is next to 250.3)
        hum = sine(N, 50, -25);
        add(hum, sine(N, 250, -25, 1.0));
        add(hum, voice(N, -20));
        CHECK(!SubAudibleDetector::detectCtcss(prepare(hum)).found);
    }

    // ---- DCS: every standard code, both polarities, under voice and noise
    {
        unsigned count = 0;
        double levelErr = 0;
        for (unsigned c = 0; c < SubAudibleDetector::DCS_CODE_COUNT; c++) {
            for (int inv = 0; inv < 2; inv++) {
                const unsigned code = SubAudibleDetector::DCS_CODES[c];
                const double level = -24;
                vector<double> x = dcs(N, code, inv, level, 0.001 * ((int)(c % 3) - 1), (c * 7) % 23 / 23.0);
                // The voice from a transmitter has nothing under 300 Hz
                add(x, highpass(voice(N, -20), 300));
                add(x, noise(N, -45));
                auto r = SubAudibleDetector::detectDcs(prepare(x));
                if (!r.found || !sameAir(code, inv, r.code, r.inverted)) {
                    cout << "DCS " << oct << code << dec << (inv ? " inverted" : "") 
                         << " got " << (r.found ? "something else: " : "nothing") 
                         << oct << r.code << dec << (r.inverted ? " inverted" : "") << endl;
                    CHECK(false);
                }
                // The reading that is reported is the one as received
                levelErr = max(levelErr, (double)fabs(r.levelDb - level));
                count++;
            }
        }
        cout << "DCS: all " << count << " code/polarity combinations found, worst level error " 
             << levelErr << " dB" << endl;
        CHECK(levelErr < 2.0);
    }
    // The code that is reported, in the polarity as received
    {
        vector<double> x = dcs(N, 0023, false, -24);
        auto r = SubAudibleDetector::detectDcs(prepare(x));
        CHECK(r.found && r.code == 0023 && !r.inverted);
        x = dcs(N, 0047, false, -24);
        r = SubAudibleDetector::detectDcs(prepare(x));
        CHECK(r.found && r.code == 0047 && !r.inverted);
        // 023 with the polarity reversed is the same air signal as 047
        x = dcs(N, 0023, true, -24);
        r = SubAudibleDetector::detectDcs(prepare(x));
        CHECK(r.found && r.code == 0047 && !r.inverted);
    }
    // The repeating DCS word has lines in its spectrum that can look like a weak tone, 
    // so together they say DCS and not a PL tone as well
    {
        unsigned toneAlso = 0, alone = 0;
        for (unsigned c = 0; c < SubAudibleDetector::DCS_CODE_COUNT; c++) {
            vector<double> x = dcs(N, SubAudibleDetector::DCS_CODES[c], c % 2, -24);
            add(x, highpass(voice(N, -20), 300));
            vector<float> p = prepare(x);
            if (SubAudibleDetector::detectCtcss(p).found) alone++;
            SubAudibleDetector::CtcssResult ct;
            SubAudibleDetector::DcsResult dc;
            SubAudibleDetector::detect(p, ct, dc);
            CHECK(dc.found);
            if (ct.found) toneAlso++;
        }
        cout << "DCS recordings that the tone detector alone calls a tone: " << alone 
             << ", together with the DCS detector: " << toneAlso << endl;
        CHECK(toneAlso == 0);
        // A real PL tone is still found, and so is one that is much louder than DCS
        vector<double> x = sine(N, 100.0, -20);
        add(x, voice(N, -20));
        SubAudibleDetector::CtcssResult ct;
        SubAudibleDetector::DcsResult dc;
        SubAudibleDetector::detect(prepare(x), ct, dc);
        CHECK(ct.found && !dc.found);
    }
    // DCS with bit errors, and with a short recording
    {
        vector<double> x = dcs(N, 0432, false, -24);
        add(x, noise(N, -32));
        auto r = SubAudibleDetector::detectDcs(prepare(x));
        CHECK(r.found && sameAir(0432, false, r.code, r.inverted));
        x = dcs(3 * 48000, 0155, false, -24);
        r = SubAudibleDetector::detectDcs(prepare(x));
        CHECK(r.found && sameAir(0155, false, r.code, r.inverted));
    }
    // ---- DCS: things that must not be taken for it
    {
        unsigned falsePos = 0;
        for (int i = 0; i < 60; i++) {
            vector<double> x = voice(N, -15 - (i % 10));
            add(x, noise(N, -50));
            if (SubAudibleDetector::detectDcs(prepare(x)).found) falsePos++;
        }
        for (unsigned t = 0; t < SubAudibleDetector::CTCSS_TONE_COUNT; t++)
            if (SubAudibleDetector::detectDcs(prepare(sine(N, SubAudibleDetector::CTCSS_TONES[t], -20))).found)
                falsePos++;
        for (int i = 0; i < 20; i++)
            if (SubAudibleDetector::detectDcs(prepare(noise(N, -30 - i))).found) falsePos++;
        cout << "DCS false alarms on 60 voice, 50 tone and 20 noise recordings: " << falsePos << endl;
        CHECK(falsePos == 0);
        CHECK(!SubAudibleDetector::detectDcs(prepare(vector<double>(N, 0.0))).found);
    }

    cout << "All sub-audible detector tests passed" << endl;
    return 0;
}
