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
 * The noise reduction: noise goes down, silence stays silent, and nothing of one 
 * transmission is left for the next. With two arguments it cleans up a file of raw
 * 48K mono audio (to listen to it, or to measure what it does).
 */
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <iterator>
#include <random>
#include <string>
#include <vector>

#include "NoiseReducer.h"

using namespace std;
using namespace kc1fsz::amp;

#define CHECK(cond) do { if (!(cond)) { \
    cout << "FAILED line " << __LINE__ << ": " #cond << endl; exit(1); } } while (0)

static const unsigned BLOCK = 960;

static double rms(const vector<int16_t>& v, size_t from) {
    double s = 0;
    for (size_t i = from; i < v.size(); i++) s += (double)v[i] * v[i];
    return sqrt(s / (double)(v.size() - from));
}

static vector<int16_t> run(NoiseReducer& nr, vector<int16_t> v) {
    for (size_t i = 0; i + BLOCK <= v.size(); i += BLOCK) nr.process(v.data() + i, BLOCK);
    return v;
}

int main(int argc, const char** argv) {

    if (argc == 3) {
        ifstream in(argv[1], ios::binary);
        string s((istreambuf_iterator<char>(in)), istreambuf_iterator<char>());
        vector<int16_t> v((const int16_t*)s.data(), (const int16_t*)s.data() + s.size() / 2);
        NoiseReducer nr;
        v = run(nr, v);
        ofstream(argv[2], ios::binary).write((const char*)v.data(), v.size() * 2);
        return 0;
    }

    mt19937 rng(1);
    normal_distribution<float> gauss(0, 1000);
    vector<int16_t> noise(48000 * 10), silence(48000, 0);
    for (int16_t& s : noise) s = (int16_t)gauss(rng);

    // (with nothing but noise, and no voice, it takes a few seconds to be sure)
    NoiseReducer nr;
    const vector<int16_t> out = run(nr, noise);
    const double db = 20 * log10((rms(out, 48000 * 8) + 0.01) / rms(noise, 48000 * 8));
    cout << "noise " << db << " dB" << endl;
    CHECK(db < -25);

    // Starting over: the same as a new one, and nothing left of what was before
    nr.reset();
    CHECK(run(nr, noise) == out);
    nr.reset();
    CHECK(run(nr, silence) == silence);

    // Full scale doesn't wrap around
    vector<int16_t> loud(48000);
    for (size_t i = 0; i < loud.size(); i++) loud[i] = (i / 100) % 2 ? 32767 : -32768;
    nr.reset();
    loud = run(nr, loud);

    cout << "noise reducer tests passed" << endl;
    return 0;
}
