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
 */
// The Resampler: under full scale, exactly what the filters make (2 ms later,
// for the limiter); audio that the filters take over full scale (a full-scale
// square wave, a 0 dBFS sound with peaks between its samples) is turned down
// to -0.1 dBFS, and never wraps around the way the q15 FIR did.
#undef NDEBUG
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>
#include <algorithm>

#include "amp/Resampler.h"

using namespace std;
using namespace kc1fsz;

static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: " __VA_ARGS__); printf("\n"); fails++; } } while (0)

static unsigned blockOf(unsigned rate) { return rate / 50; }

// The filter on its own, the way CMSIS-DSP's q15 FIR does it but with no wrap
// around: the reference
static vector<double> reference(const vector<int16_t>& in, unsigned inRate, unsigned outRate) {
    const int16_t* h; unsigned taps;
    if (inRate == 8000 || outRate == 8000) { h = amp::Resampler::F1_COEFFS; taps = amp::Resampler::F1_TAPS; }
    else { h = amp::Resampler::F16_COEFFS; taps = amp::Resampler::F16_TAPS; }
    // At 48K
    vector<int32_t> x;
    if (inRate < 48000) {
        for (int16_t v : in)
            for (unsigned j = 0; j < 48000 / inRate; j++)
                x.push_back(v);
    } else
        x.assign(in.begin(), in.end());
    const unsigned step = outRate < 48000 ? 48000 / outRate : 1;
    vector<double> y;
    for (size_t k = 0; k < x.size(); k += step) {
        int64_t a = 0;
        for (unsigned i = 0; i < taps; i++) {
            const long j = (long)k - (long)(taps - 1) + (long)i;
            if (j >= 0)
                a += (int64_t)x[j] * h[i];
        }
        y.push_back((double)(a >> 15));
    }
    return y;
}

static vector<int16_t> run(const vector<int16_t>& in, unsigned inRate, unsigned outRate) {
    amp::Resampler r;
    r.setRates(inRate, outRate);
    vector<int16_t> out;
    const unsigned bi = blockOf(inRate), bo = blockOf(outRate);
    vector<int16_t> b(bo);
    for (size_t i = 0; i + bi <= in.size(); i += bi) {
        r.resample(in.data() + i, bi, b.data(), bo);
        out.insert(out.end(), b.begin(), b.end());
    }
    return out;
}

static const double CEILING = std::floor(32768.0 * std::pow(10.0, -0.1 / 20.0));

// Under full scale: the same, sample for sample, 2 ms later
static void exact(unsigned inRate, unsigned outRate) {
    vector<int16_t> in;
    for (unsigned n = 0; n < inRate; n++) {
        const double t = (double)n / inRate;
        in.push_back((int16_t)lround(8000 * sin(2 * M_PI * 440 * t) + 5000 * sin(2 * M_PI * 1300 * t + 1) +
            3000 * sin(2 * M_PI * 2900 * t + 2)));
    }
    const auto ref = reference(in, inRate, outRate);
    const auto out = run(in, inRate, outRate);
    const unsigned d = outRate / 500;
    unsigned diff = 0;
    for (size_t n = 0; n + d < out.size(); n++)
        if (out[n + d] != (int16_t)ref[n])
            diff++;
    printf("%5u -> %5u under full scale: %u of %zu samples differ\n", inRate, outRate, diff, out.size() - d);
    CHECK(diff == 0, "%u -> %u: not the same as the filter", inRate, outRate);
}

// Over: never above the ceiling, never wrapped (a big sample of the wrong sign)
static void over(const char* what, const vector<int16_t>& in, unsigned inRate, unsigned outRate) {
    const auto ref = reference(in, inRate, outRate);
    const auto out = run(in, inRate, outRate);
    const unsigned d = outRate / 500;
    double refPeak = 0;
    for (double v : ref) refPeak = max(refPeak, fabs(v));
    int peak = 0;
    unsigned wrapped = 0;
    for (size_t n = 0; n + d < out.size(); n++) {
        peak = max(peak, abs((int)out[n + d]));
        if (fabs(ref[n]) > 16000 && (out[n + d] > 0) != (ref[n] > 0))
            wrapped++;
    }
    printf("%5u -> %5u %s: the filter peaks at %+.2f dBFS, out %+.2f dBFS, %u wrapped\n", inRate, outRate, what,
        20 * log10(refPeak / 32768), 20 * log10(peak / 32768.0), wrapped);
    CHECK(refPeak > 32767, "%s: the filter should go over full scale here", what);
    CHECK(peak <= CEILING, "%s: over the ceiling", what);
    CHECK(wrapped == 0, "%s: wrapped around", what);
}

int main() {
    exact(8000, 48000);
    exact(48000, 8000);
    exact(16000, 48000);
    exact(48000, 16000);

    for (unsigned inRate : { 8000u, 16000u, 48000u }) {
        // A full-scale square wave (overdriven audio, flat at the top)
        vector<int16_t> sq;
        for (unsigned n = 0; n < inRate; n++)
            sq.push_back(fmod((double)n * 300 / inRate, 1.0) < 0.5 ? 32767 : -32767);
        if (inRate == 48000) {
            over("full-scale square", sq, 48000, 8000);
            over("full-scale square", sq, 48000, 16000);
        } else
            over("full-scale square", sq, inRate, 48000);
    }
    // A sound whose samples are at full scale and no more, but whose peaks between
    // them are 3 dB over (inRate / 4 at 45 degrees)
    for (unsigned inRate : { 8000u, 16000u }) {
        // (a quarter of the sampling rate, 45 degrees off: every sample is at 
        // +-32767, the tone's peaks are 3 dB higher, in between)
        vector<int16_t> s;
        for (unsigned n = 0; n < inRate; n++)
            s.push_back((int16_t)std::clamp(lround(32767 * sqrt(2.0) * sin(M_PI / 2 * n + M_PI / 4)), -32767L, 32767L));
        over("0 dBFS, peaks 3 dB over between the samples", s, inRate, 48000);
    }

    if (fails) {
        printf("%d failure(s)\n", fails);
        return 1;
    }
    printf("resampler ok\n");
    return 0;
}
