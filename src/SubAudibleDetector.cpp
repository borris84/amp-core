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
#include <algorithm>
#include <cmath>
#include <cstdio>

#include "amp/Ampersand.h"
#include "SubAudibleDetector.h"

using namespace std;

namespace kc1fsz {
    namespace amp {

// The 50 standard CTCSS tones (EIA/TIA plus the common extras)
const float SubAudibleDetector::CTCSS_TONES[CTCSS_TONE_COUNT] = {
    67.0, 69.3, 71.9, 74.4, 77.0, 79.7, 82.5, 85.4, 88.5, 91.5, 94.8, 97.4, 100.0, 
    103.5, 107.2, 110.9, 114.8, 118.8, 123.0, 127.3, 131.8, 136.5, 141.3, 146.2, 
    151.4, 156.7, 159.8, 162.2, 165.5, 167.9, 171.3, 173.8, 177.3, 179.9, 183.5, 
    186.2, 189.9, 192.8, 196.6, 199.5, 203.5, 206.5, 210.7, 218.1, 225.7, 229.1, 
    233.6, 241.8, 250.3, 254.1 };

// The 83 standard DCS codes (octal)
const uint16_t SubAudibleDetector::DCS_CODES[DCS_CODE_COUNT] = {
    0023, 0025, 0026, 0031, 0032, 0043, 0047, 0051, 0054, 0065, 0071, 0072, 0073, 0074, 
    0114, 0115, 0116, 0125, 0131, 0132, 0134, 0143, 0152, 0155, 0156, 0162, 0165, 0172, 
    0174, 0205, 0223, 0226, 0243, 0244, 0245, 0251, 0261, 0263, 0265, 0271, 0306, 0311, 
    0315, 0331, 0343, 0346, 0351, 0364, 0365, 0371, 0411, 0412, 0413, 0423, 0431, 0432, 
    0445, 0464, 0465, 0466, 0503, 0506, 0516, 0532, 0546, 0565, 0606, 0612, 0624, 0627, 
    0631, 0632, 0654, 0662, 0664, 0703, 0712, 0723, 0731, 0732, 0734, 0743, 0754 };

static const double PI = 3.14159265358979323846;
#ifndef SAD_SIDE_RATIO
#define SAD_SIDE_RATIO 10.0
#endif
static const double SIDE_RATIO = SAD_SIDE_RATIO;
static const unsigned DCS_BITS = 23;
static const uint32_t DCS_MASK = (1u << DCS_BITS) - 1;

uint32_t SubAudibleDetector::dcsWord(unsigned code) {
    // 12 data bits: the code and the marker (1 0 0 in the top three, so it goes 
    // out as 0 0 1 since the low bit is sent first)
    const uint32_t data = (0x4u << 9) | (code & 0x1ff);
    // 11 check bits: the remainder of data * x^11 divided by the Golay generator
    uint32_t v = data << 11;
    const uint32_t g = 0xC75;
    for (int bit = 22; bit >= 11; bit--)
        if (v & (1u << bit))
            v ^= g << (bit - 11);
    return (v << 12) | data;
}

static uint32_t rotate23(uint32_t w, unsigned k) {
    k %= DCS_BITS;
    return ((w << k) | (w >> (DCS_BITS - k))) & DCS_MASK;
}

vector<float> SubAudibleDetector::decimate(const vector<PCM16Frame>& audio, 
    unsigned startFrame, unsigned endFrame) {
    // Averaging 48 samples: 48 kHz -> 1 kHz with a low-pass that is flat enough 
    // below 300 Hz (and corrected for in the levels)
    vector<float> out;
    if (endFrame > audio.size())
        endFrame = audio.size();
    for (unsigned j = startFrame; j < endFrame; j++) {
        const int16_t* p = audio.at(j).data();
        for (unsigned i = 0; i + 48 <= BLOCK_SIZE_48K; i += 48) {
            float acc = 0;
            for (unsigned k = 0; k < 48; k++)
                acc += p[i + k];
            out.push_back(acc / (48.0f * 32768.0f));
        }
    }
    return out;
}

// ----- CTCSS ----------------------------------------------------------------

// Power (magnitude squared of the windowed DFT) at one frequency
static double goertzelPower(const float* x, const float* win, unsigned n, double hz) {
    const double w = 2.0 * PI * hz / 1000.0;
    const double c = 2.0 * cos(w);
    double s1 = 0, s2 = 0;
    for (unsigned i = 0; i < n; i++) {
        const double s0 = x[i] * win[i] + c * s1 - s2;
        s2 = s1;
        s1 = s0;
    }
    return s1 * s1 + s2 * s2 - c * s1 * s2;
}

// The boxcar that makes the 1 kHz signal has this gain at f
static double decimationGain(double hz) {
    const double a = PI * hz / 48000.0;
    return sin(a * 48.0) / (48.0 * sin(a));
}

SubAudibleDetector::CtcssResult SubAudibleDetector::detectCtcss(const vector<float>& x) {

    CtcssResult result;

    // Windows of 2 seconds (1 second for short recordings), spread over the 
    // recording
    unsigned n = 2000;
    if (x.size() < 1000)
        return result;
    if (x.size() < 2000)
        n = x.size();
    const unsigned maxWindows = 6;
    unsigned windows = 1;
    if (x.size() > n)
        windows = min(maxWindows, 1 + (unsigned)((x.size() - n) / 500));
    const unsigned span = x.size() - n;

    vector<float> win(n);
    for (unsigned i = 0; i < n; i++)
        win[i] = 0.5f - 0.5f * cos(2.0 * PI * i / (n - 1));
    const double winSum = n / 2.0;

    struct Hit { float toneHz, measuredHz, level; unsigned toneIx; };
    vector<Hit> hits;

    for (unsigned w = 0; w < windows; w++) {

        const unsigned start = windows > 1 ? (span * w) / (windows - 1) : 0;
        // Take out the DC, which would leak into the lowest tones
        vector<float> seg(x.begin() + start, x.begin() + start + n);
        double mean = 0;
        for (float v : seg)
            mean += v;
        mean /= n;
        for (float& v : seg)
            v -= (float)mean;

        // The power at each tone and the typical level of the rest
        double p[CTCSS_TONE_COUNT];
        for (unsigned t = 0; t < CTCSS_TONE_COUNT; t++)
            p[t] = goertzelPower(seg.data(), win.data(), n, CTCSS_TONES[t]);
        double sorted[CTCSS_TONE_COUNT];
        copy(p, p + CTCSS_TONE_COUNT, sorted);
        sort(sorted, sorted + CTCSS_TONE_COUNT);
        const double floorPower = max(sorted[CTCSS_TONE_COUNT / 2], 1e-18);
        unsigned best = 0;
        for (unsigned t = 1; t < CTCSS_TONE_COUNT; t++)
            if (p[t] > p[best])
                best = t;

        // Find where the tone really is, within a few Hz of the standard one
        double bestHz = CTCSS_TONES[best], bestP = 0;
        for (double hz = CTCSS_TONES[best] - 3.0; hz <= CTCSS_TONES[best] + 3.0; hz += 0.1) {
            if (hz < 55)
                continue;
            const double pw = goertzelPower(seg.data(), win.data(), n, hz);
            if (pw > bestP) {
                bestP = pw;
                bestHz = hz;
            }
        }
        // A tone stands well above everything else...
        if (bestP < floorPower * 100.0)
            continue;
        // ... and is narrow: the pitch of a voice is a broad hump, so there is 
        // nearly as much power a few Hz to either side of it (a real tone is 15 
        // dB or more above its sides, even under voice; a voice 8 dB or less)
        {
            double side = 0;
            for (double off : { -7.0, -5.0, 5.0, 7.0 })
                side += goertzelPower(seg.data(), win.data(), n, bestHz + off);
            side /= 4.0;
#ifdef SAD_DEBUG
            fprintf(stderr, "SAD tone %.1f at %.1f: over floor %.1f dB, over sides %.1f dB\n", 
                CTCSS_TONES[best], bestHz, 10 * log10(bestP / floorPower), 10 * log10(bestP / side));
#endif
            if (bestP < side * SIDE_RATIO)
                continue;
        }
        // Sitting between standard tones isn't a CTCSS tone
        if (fabs(bestHz - CTCSS_TONES[best]) > 0.7)
            continue;
        // Peak amplitude of the sine (1.0 = full scale)
        const double amp = 2.0 * sqrt(bestP) / winSum / fabs(decimationGain(bestHz));
        const double db = 20.0 * log10(max(amp, 1e-9));
        if (db < -55.0)
            continue;

        // Mains hum looks like a tone at a multiple of 50 or 60 Hz (180 Hz
        // is both a hum harmonic and a standard tone): if the hum's own 
        // fundamental is there too, that's what this is.
        bool hum = false;
        for (double mains : { 50.0, 60.0 }) {
            const double k = round(bestHz / mains);
            if (k >= 2 && fabs(bestHz - k * mains) < 0.4) {
                const double fund = goertzelPower(seg.data(), win.data(), n, mains);
                if (fund > bestP * 0.03)
                    hum = true;
            }
        }
        if (hum)
            continue;

        hits.push_back({ CTCSS_TONES[best], (float)bestHz, (float)db, best });
    }

    if (hits.empty())
        return result;

    // Most of the recording has to have the same tone, at the same frequency 
    // (a tone doesn't wander, the pitch of a voice does)
    unsigned bestCount = 0, bestTone = 0;
    for (const Hit& h : hits) {
        unsigned count = 0;
        for (const Hit& o : hits)
            if (o.toneIx == h.toneIx && fabs(o.measuredHz - h.measuredHz) <= 0.4)
                count++;
        if (count > bestCount) {
            bestCount = count;
            bestTone = h.toneIx;
        }
    }
    if (bestCount * 2 < windows || (windows >= 3 && bestCount < 2))
        return result;

    vector<float> levels, freqs;
    for (const Hit& h : hits) {
        if (h.toneIx == bestTone) {
            levels.push_back(h.level);
            freqs.push_back(h.measuredHz);
        }
    }
    sort(levels.begin(), levels.end());
    sort(freqs.begin(), freqs.end());
    result.found = true;
    result.toneHz = CTCSS_TONES[bestTone];
    result.measuredHz = freqs[freqs.size() / 2];
    result.levelDb = levels[levels.size() / 2];
    return result;
}

// ----- Both -----------------------------------------------------------------

void SubAudibleDetector::detect(const vector<float>& x1k, CtcssResult& ctcss, DcsResult& dcs) {
    ctcss = detectCtcss(x1k);
    dcs = detectDcs(x1k);
    if (ctcss.found && dcs.found && ctcss.levelDb < dcs.levelDb + 6.0f)
        ctcss = CtcssResult();
}

// ----- DCS ------------------------------------------------------------------

SubAudibleDetector::DcsResult SubAudibleDetector::detectDcs(const vector<float>& in) {

    DcsResult result;
    const double bitPeriod = 1000.0 / 134.4;

    // About 6 words are needed to see that it repeats; no need for more than 
    // 8 seconds.
    if (in.size() < 1000)
        return result;
    const unsigned n = min((size_t)8000, in.size());

    // Remove the DC and smooth a little
    vector<float> x(in.begin(), in.begin() + n);
    double mean = 0;
    for (float v : x)
        mean += v;
    mean /= n;
    for (float& v : x)
        v -= (float)mean;
    {
        vector<float> y(x);
        for (unsigned i = 1; i + 1 < n; i++)
            y[i] = (x[i - 1] + x[i] + x[i + 1]) / 3.0f;
        x.swap(y);
    }

    // Running sum, so that the integral over any stretch is a subtraction
    vector<double> cum(n + 1, 0.0);
    for (unsigned i = 0; i < n; i++)
        cum[i + 1] = cum[i] + x[i];
    auto cumAt = [&](double t) {
        const unsigned i = (unsigned)t;
        if (i >= n)
            return cum[n];
        return cum[i] + (t - i) * x[i];
    };

    // Try a number of positions for the bit boundaries; the right one makes the 
    // word repeat every 23 bits.
    const unsigned PHASES = 16;
    double bestAgree = 0, bestLevel = 0;
    uint32_t bestWord = 0;
    unsigned bestBits = 0;
    for (unsigned ph = 0; ph < PHASES; ph++) {
        const double off = ph * bitPeriod / PHASES;
        unsigned ones[DCS_BITS] = { 0 }, total[DCS_BITS] = { 0 };
        unsigned bitCount = 0;
        double magSum = 0;
        for (unsigned k = 0; off + (k + 1) * bitPeriod <= n; k++) {
            const double a = off + k * bitPeriod;
            const double s = cumAt(a + bitPeriod) - cumAt(a);
            const unsigned j = k % DCS_BITS;
            total[j]++;
            if (s > 0)
                ones[j]++;
            magSum += fabs(s);
            bitCount++;
        }
        if (bitCount < DCS_BITS * 6)
            continue;
        unsigned agree = 0;
        uint32_t word = 0;
        for (unsigned j = 0; j < DCS_BITS; j++) {
            const unsigned zeros = total[j] - ones[j];
            agree += max(ones[j], zeros);
            if (ones[j] > zeros)
                word |= 1u << j;
        }
        const double frac = (double)agree / bitCount;
        if (frac > bestAgree) {
            bestAgree = frac;
            bestWord = word;
            bestBits = bitCount;
            bestLevel = magSum / bitCount / bitPeriod;
        }
    }
    // Random bits fold to about 0.6; a repeating word is far above that
    if (bestBits == 0 || bestAgree < 0.88)
        return result;

    // Which code is it? The pattern can start anywhere in the word, and the
    // polarity can be reversed.
    int bestNormal = 99, bestInverted = 99;
    unsigned codeNormal = 0, codeInverted = 0;
    for (unsigned c = 0; c < DCS_CODE_COUNT; c++) {
        const uint32_t w = dcsWord(DCS_CODES[c]);
        for (unsigned k = 0; k < DCS_BITS; k++) {
            const uint32_t r = rotate23(w, k);
            const int d = __builtin_popcount(bestWord ^ r);
            const int dInv = __builtin_popcount((bestWord ^ DCS_MASK) ^ r);
            if (d < bestNormal) {
                bestNormal = d;
                codeNormal = DCS_CODES[c];
            }
            if (dInv < bestInverted) {
                bestInverted = dInv;
                codeInverted = DCS_CODES[c];
            }
        }
    }
    // Most codes can also be read as another code with the polarity reversed. The
    // polarity as received is what we report.
    unsigned bestCode = 0;
    bool bestInv = false;
    if (bestNormal <= 2 && bestNormal <= bestInverted) {
        bestCode = codeNormal;
    } else if (bestInverted <= 2) {
        bestCode = codeInverted;
        bestInv = true;
    } else {
        return result;
    }

    // The level of the data: fold the signal on the length of the word so that 
    // the repeats add up and anything that isn't the data (voice, noise) averages 
    // away, then take the RMS of what's left.
    {
        const double period = DCS_BITS * bitPeriod;
        const unsigned bins = (unsigned)period + 1;
        vector<double> sum(bins, 0.0);
        vector<unsigned> cnt(bins, 0);
        for (unsigned i = 0; i < n; i++) {
            const unsigned b = (unsigned)fmod((double)i, period);
            sum[b] += in[i] - mean;
            cnt[b]++;
        }
        double sq = 0;
        unsigned used = 0;
        for (unsigned b = 0; b < bins; b++) {
            if (cnt[b] == 0)
                continue;
            const double v = sum[b] / cnt[b];
            sq += v * v;
            used++;
        }
        bestLevel = used ? sqrt(sq / used) : 0;
    }

    result.found = true;
    result.code = bestCode;
    result.inverted = bestInv;
    result.levelDb = 20.0 * log10(max(bestLevel, 1e-9));
    return result;
}

    }
}
