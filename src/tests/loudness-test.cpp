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
// Loudness (BS.1770): known answers, the gates, normalizing and its ceiling
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <vector>

#include "Loudness.h"

using namespace std;
using namespace kc1fsz::amp;

#define check(x) do { if (!(x)) { cerr << "FAILED: " #x << endl; exit(1); } } while (0)

static vector<int16_t> sine(double amp, double hz, double sec) {
    vector<int16_t> v((size_t)(sec * 48000));
    for (size_t i = 0; i < v.size(); i++)
        v[i] = (int16_t)lrint(32767.0 * amp * sin(2 * M_PI * hz * i / 48000.0));
    return v;
}

int main() {
    // BS.1770 is calibrated so that a full scale 997 Hz sine is -3.01 LUFS
    {
        auto v = sine(1.0, 997, 5);
        const double l = Loudness::integrated48k(v.data(), v.size());
        cout << "997 Hz full scale: " << l << " LUFS" << endl;
        check(fabs(l - -3.01) < 0.1);
        auto w = sine(0.1, 997, 5);
        const double m = Loudness::integrated48k(w.data(), w.size());
        cout << "997 Hz at -20 dBFS: " << m << " LUFS" << endl;
        check(fabs(m - -23.01) < 0.1);
    }
    // Silence is gated out
    {
        auto v = sine(0.1, 997, 5);
        v.resize(v.size() * 2, 0);
        const double l = Loudness::integrated48k(v.data(), v.size());
        cout << "with as much silence after: " << l << " LUFS" << endl;
        check(fabs(l - -23.01) < 0.2);
        vector<int16_t> z(48000, 0);
        check(Loudness::integrated48k(z.data(), z.size()) <= -199);
    }
    // Normalizing (a quiet one up to -23)
    {
        auto v = sine(0.01, 997, 3);
        double before, after;
        const double g = Loudness::normalize48k(v, -23.0, -1.0, &before, &after);
        cout << "normalized " << before << " -> " << after << " LUFS (" << g << " dB)" << endl;
        check(fabs(after - -23.0) < 0.2);
    }
    // ... but never over the ceiling: -1 LUFS would need the peak over full scale
    {
        auto v = sine(0.5, 997, 3);
        double before, after;
        const double g = Loudness::normalize48k(v, -1.0, -1.0, &before, &after);
        int peak = 0;
        for (auto s : v) peak = max(peak, abs((int)s));
        const double peakDb = 20 * log10(peak / 32768.0);
        cout << "ceiling: " << g << " dB, peak " << peakDb << " dBFS" << endl;
        check(peakDb <= -0.95 && peakDb > -1.2);
    }
    // Short (under one 400 ms block): still measured
    {
        auto v = sine(0.1, 997, 0.2);
        const double l = Loudness::integrated48k(v.data(), v.size());
        cout << "200 ms: " << l << " LUFS" << endl;
        check(fabs(l - -23.01) < 0.3);
    }
    // Silence cut off both ends (speech engines put some there), with a little kept
    {
        vector<int16_t> v(48 * 300, 0);                 // 300 ms of silence
        auto tone = sine(0.1, 997, 1.0);
        v.insert(v.end(), tone.begin(), tone.end());
        v.resize(v.size() + 48 * 500, 3);               // 500 ms of near silence
        unsigned lead, tail;
        Loudness::trimSilence48k(v, -50.0, 10, 30, &lead, &tail);
        cout << "trimmed " << lead << " ms at the start, " << tail << " ms at the end, "
             << v.size() / 48 << " ms left" << endl;
        check(lead >= 285 && lead <= 290);
        check(tail >= 465 && tail <= 470);
        check(v.size() / 48 >= 1035 && v.size() / 48 <= 1045);
        // All silence: left alone
        vector<int16_t> z(4800, 0);
        Loudness::trimSilence48k(z, -50.0, 10, 30, &lead, &tail);
        check(z.size() == 4800 && lead == 0 && tail == 0);
    }
    cout << "Loudness OK" << endl;
    return 0;
}
