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

#include "Loudness.h"

using namespace std;

namespace kc1fsz {
    namespace amp {

namespace {

// A biquad (direct form I)
struct Biquad {
    double b0, b1, b2, a1, a2;
    double x1 = 0, x2 = 0, y1 = 0, y2 = 0;
    double run(double x) {
        const double y = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
        x2 = x1; x1 = x; y2 = y1; y1 = y;
        return y;
    }
};

// BS.1770's K-weighting at 48 kHz: a high shelf (the head), then a high pass
vector<double> kWeighted(const int16_t* pcm, size_t n) {
    Biquad shelf { 1.53512485958697, -2.69169618940638, 1.19839281085285,
        -1.69065929318241, 0.73248077421585 };
    Biquad hp { 1.0, -2.0, 1.0, -1.99004745483398, 0.99007225036621 };
    vector<double> out(n);
    for (size_t i = 0; i < n; i++)
        out[i] = hp.run(shelf.run(pcm[i] / 32768.0));
    return out;
}

double lufsOf(double meanSquare) {
    return meanSquare > 0 ? -0.691 + 10.0 * log10(meanSquare) : -200.0;
}

}

double Loudness::integrated48k(const int16_t* pcm, size_t n) {
    if (n == 0)
        return -200.0;
    const vector<double> y = kWeighted(pcm, n);
    const size_t block = 19200, step = 4800;
    vector<double> z;
    if (n < block) {
        double s = 0;
        for (double v : y) s += v * v;
        z.push_back(s / n);
    } else
        for (size_t start = 0; start + block <= n; start += step) {
            double s = 0;
            for (size_t i = start; i < start + block; i++) s += y[i] * y[i];
            z.push_back(s / block);
        }
    // Absolute gate
    vector<double> kept;
    for (double v : z)
        if (lufsOf(v) > -70.0)
            kept.push_back(v);
    if (kept.empty())
        return -200.0;
    double mean = 0;
    for (double v : kept) mean += v;
    mean /= kept.size();
    // Relative gate, 10 LU under what passed the absolute one
    const double rel = lufsOf(mean) - 10.0;
    double s = 0;
    size_t c = 0;
    for (double v : kept)
        if (lufsOf(v) > rel) { s += v; c++; }
    return c ? lufsOf(s / c) : lufsOf(mean);
}

double Loudness::normalize48k(vector<int16_t>& pcm, double targetLufs, double ceilingDbfs,
    double* before, double* after) {
    const double l = integrated48k(pcm.data(), pcm.size());
    if (before) *before = l;
    if (l <= -199.0) {
        if (after) *after = l;
        return 0;
    }
    double gainDb = targetLufs - l;
    int peak = 0;
    for (int16_t v : pcm)
        peak = max(peak, abs((int)v));
    if (peak > 0) {
        const double peakDb = 20.0 * log10(peak / 32768.0);
        gainDb = min(gainDb, ceilingDbfs - peakDb);
    }
    const double g = pow(10.0, gainDb / 20.0);
    for (int16_t& v : pcm) {
        const double s = v * g;
        v = (int16_t)max(-32768.0, min(32767.0, round(s)));
    }
    if (after) *after = integrated48k(pcm.data(), pcm.size());
    return gainDb;
}

void Loudness::trimSilence48k(std::vector<int16_t>& pcm, double thresholdDbfs,
    unsigned keepLeadMs, unsigned keepTailMs, unsigned* leadMs, unsigned* tailMs) {
    if (leadMs) *leadMs = 0;
    if (tailMs) *tailMs = 0;
    const size_t piece = 48 * 5;
    const size_t pieces = pcm.size() / piece + (pcm.size() % piece ? 1 : 0);
    const double threshold = 32768.0 * std::pow(10.0, thresholdDbfs / 20.0);
    const double thresholdSq = threshold * threshold;
    auto loud = [&](size_t k) {
        const size_t from = k * piece, to = std::min(pcm.size(), from + piece);
        double sum = 0;
        for (size_t i = from; i < to; i++)
            sum += (double)pcm[i] * (double)pcm[i];
        return sum / (double)(to - from) > thresholdSq;
    };
    size_t first = pieces, last = 0;
    for (size_t k = 0; k < pieces; k++)
        if (loud(k)) { first = k; break; }
    if (first == pieces)
        return;
    for (size_t k = pieces; k-- > 0; )
        if (loud(k)) { last = k; break; }
    const size_t keepLead = (size_t)keepLeadMs * 48, keepTail = (size_t)keepTailMs * 48;
    const size_t start = first * piece > keepLead ? first * piece - keepLead : 0;
    const size_t end = std::min(pcm.size(), std::min(pcm.size(), (last + 1) * piece) + keepTail);
    if (leadMs) *leadMs = (unsigned)(start / 48);
    if (tailMs) *tailMs = (unsigned)((pcm.size() - end) / 48);
    pcm.erase(pcm.begin() + end, pcm.end());
    pcm.erase(pcm.begin(), pcm.begin() + start);
}

    }
}
