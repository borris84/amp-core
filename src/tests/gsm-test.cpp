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
#include <cassert>
#include <cmath>
#include <cstdlib>
#include <cstdint>
#include <iostream>

#include "Transcoder_GSM.h"

#define check(x) do { if (!(x)) { std::cerr << "FAILED: " #x << std::endl; std::exit(1); } } while (0)

// GSM 06.10 round trip: a 1 kHz tone comes back as a 1 kHz tone of about the
// same level (GSM is lossy, so only roughly)
static void gsmTest1() {
    kc1fsz::Transcoder_GSM t;
    double inE = 0, outE = 0, cross = 0;
    int16_t pcm[160], back[160];
    uint8_t code[33];
    for (unsigned f = 0; f < 50; f++) {
        for (unsigned i = 0; i < 160; i++)
            pcm[i] = (int16_t)(8000.0 * std::sin(2.0 * M_PI * 1000.0 * (f * 160 + i) / 8000.0));
        check(t.encode(pcm, 160, code, 33));
        check(t.decode(code, 33, back, 160));
        if (f < 5)
            continue;
        for (unsigned i = 0; i < 160; i++) {
            inE += (double)pcm[i] * pcm[i];
            outE += (double)back[i] * back[i];
        }
        // (energy at 1 kHz in the output, any phase)
        double re = 0, im = 0;
        for (unsigned i = 0; i < 160; i++) {
            re += back[i] * std::cos(2.0 * M_PI * 1000.0 * i / 8000.0);
            im += back[i] * std::sin(2.0 * M_PI * 1000.0 * i / 8000.0);
        }
        cross += (re * re + im * im) / 80.0;
    }
    const double levelDb = 10.0 * std::log10(outE / inE);
    const double toneShare = cross / outE;
    check(levelDb > -3.0 && levelDb < 3.0);
    check(toneShare > 0.8);
    // Wrong sizes are refused
    check(!t.decode(code, 32, back, 160));
    check(!t.encode(pcm, 159, code, 33));
    std::cout << "GSM round trip OK (" << levelDb << " dB, " << toneShare << " at 1 kHz)" << std::endl;
}

// Silence in, silence out (EchoLink fills the end of a transmission with it)
static void gsmSilence() {
    kc1fsz::Transcoder_GSM t, d;
    int16_t z[160] = { 0 }, back[160];
    uint8_t code[33];
    double e = 0;
    for (unsigned f = 0; f < 20; f++) {
        check(t.encode(z, 160, code, 33));
        check(d.decode(code, 33, back, 160));
        for (unsigned i = 0; i < 160; i++)
            e += (double)back[i] * back[i];
    }
    const double db = e > 0 ? 10.0 * std::log10(e / (20 * 160) / (32768.0 * 32768.0)) : -200;
    check(db < -60);
    std::cout << "GSM silence OK (" << db << " dBFS)" << std::endl;
}

int main(int, const char**) {
    gsmTest1();
    gsmSilence();
    return 0;
}
