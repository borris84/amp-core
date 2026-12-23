/**
 * Copyright (C) 2026, Bruce MacKinnon KC1FSZ, Patrick Perdue, N2DYI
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
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace kc1fsz {
    namespace amp {

/**
 * Finds the DTMF digits in 8K audio, 10 ms (80 samples) at a time.
 *
 * A block is a digit when nearly all of the power of the last 20 ms is in one low tone
 * and one high tone. That is what keeps voices out, so the tones can differ a lot in
 * level (as they do from a radio or a microphone without the usual de-emphasis), and
 * there is no check of the harmonics: twice 697 Hz is so close to 1477 Hz that such a
 * check takes a good 3 for a distorted one. (That, and giving up on a digit after one bad
 * block in it, is why this is used and not DTMFDetector2.)
 */
class DtmfDecoder {
public:

    static const unsigned BLOCK = 80;

    /**
     * @return The digit that was recognized in this block, once for each press, or 0.
     */
    char process(const int16_t* block) {

        memmove(_x, _x + BLOCK, (N - BLOCK) * sizeof(float));
        for (unsigned i = 0; i < BLOCK; i++)
            _x[N - BLOCK + i] = (float)block[i] / 32768.0f;
        const char d = _digitInWindow();

        // The digit that was reported is over when it hasn't been there for 30 ms
        if (_reported) {
            if (d == _reported)
                _missing = 0;
            else if (++_missing >= 3)
                _reported = 0;
        }
        // 3 blocks in a row, so a tone of 40 ms
        if (d && d == _candidate)
            _count++;
        else {
            _candidate = d;
            _count = d ? 1 : 0;
        }
        if (d && _count >= 3 && d != _reported) {
            _reported = d;
            _missing = 0;
            return d;
        }
        return 0;
    }

    /** The levels of the tones of the last block with a digit in it, dB (0 is full scale) */
    float getLowDb() const { return _lowDb; }
    float getHighDb() const { return _highDb; }

private:

    static const unsigned N = 160;

    /** The power of the audio at a frequency (Goertzel) */
    float _power(float hz) const {
        const float k = 2.0f * std::cos(2.0f * 3.14159265f * hz / 8000.0f);
        float a = 0, b = 0;
        for (unsigned i = 0; i < N; i++) {
            const float r = k * a - b + _x[i];
            b = a;
            a = r;
        }
        return (a * a + b * b - k * a * b) * 2.0f / (float)(N * N);
    }

    char _digitInWindow() {

        static const float LOW[4] = { 697, 770, 852, 941 };
        static const float HIGH[4] = { 1209, 1336, 1477, 1633 };

        float total = 0;
        for (unsigned i = 0; i < N; i++)
            total += _x[i] * _x[i];
        total /= (float)N;
        // -50 dB
        if (total < 1e-5f)
            return 0;

        float low[4], high[4];
        unsigned l = 0, h = 0;
        for (unsigned i = 0; i < 4; i++) {
            low[i] = _power(LOW[i]);
            high[i] = _power(HIGH[i]);
            if (low[i] > low[l])
                l = i;
            if (high[i] > high[h])
                h = i;
        }
        // Tones may be off by 1.5%, which is much of what this window can tell apart
        for (const float f : { 0.985f, 1.015f }) {
            low[l] = std::max(low[l], _power(LOW[l] * f));
            high[h] = std::max(high[h], _power(HIGH[h] * f));
        }
        // The high tone up to 10 dB over the low one, or 12 dB under it
        if (high[h] > low[l] * 10.0f || low[l] > high[h] * 15.85f)
            return 0;
        if (low[l] + high[h] < total * 0.7f)
            return 0;
        // The others are at least 8 dB down
        for (unsigned i = 0; i < 4; i++)
            if ((i != l && low[i] > low[l] * 0.16f) || (i != h && high[i] > high[h] * 0.16f))
                return 0;

        _lowDb = 10.0f * std::log10(low[l] * 2.0f);
        _highDb = 10.0f * std::log10(high[h] * 2.0f);
        return "123A456B789C*0#D"[l * 4 + h];
    }

    float _x[N] = { };
    char _candidate = 0;
    unsigned _count = 0;
    char _reported = 0;
    unsigned _missing = 0;
    float _lowDb = -99, _highDb = -99;
};

    }
}
