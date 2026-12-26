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
 * Hears that a caller is sending DTMF, to mute it (see BridgeIn::setDtmfMute()): 8K audio,
 * 5 ms at a time. Which digit it is, and how many, hardly matters (DtmfDecoder is for that). 
 * What matters is that it is quick, and that a voice is next to never taken for a digit: 
 * that would cut off someone who is talking.
 *
 * A window of 20 ms can be DTMF if most of its power is in one low and one high tone.
 * Voices do that too now and then, so the same two tones have to go on, with the right 
 * frequencies (measured by how their phases move in 10 ms) and a steady level, in one 
 * of these ways:
 *
 * - very clean, for 40 ms
 * - less clean (noise, a poor radio), for 100 ms
 * - clean for only 25 ms, and then it is suddenly gone: what is left of a digit when 
 *   the caller's own node mutes it, but not at once
 *
 * The limits were set with 10.8 hours of recorded speech (LibriSpeech dev-clean and
 * test-clean), which is never taken for DTMF, as it is or as five kinds of radio would send
 * it. In 5.1 hours of other speech (dev-other) it happened 0 times as it is, and twice in 
 * the five together. (tests/dtmf-mute-test.cpp does this with a file of speech.)
 */
class DtmfMuteDetector {
public:

    static const unsigned BLOCK = 40;

    void reset() { *this = DtmfMuteDetector(); }

    /** @return The digit, for each block in which it's sure that there is one, or 0. */
    char process(const int16_t* block) {
        memmove(_x, _x + BLOCK, (N - BLOCK) * sizeof(float));
        for (unsigned i = 0; i < BLOCK; i++)
            _x[N - BLOCK + i] = (float)block[i] / 32768.0f;
        _slot = (_slot + 1) % 3;
        _analyze();

        const int last = _digit;
        const bool same = _w.digit >= 0 && _w.digit == last;
        _count(_clean, same, CLEAN);
        _count(_poor, same, POOR);
        _count(_short, same, SHORT);
        if (_w.digit >= 0)
            _digit = _w.digit;

        bool sure = _clean >= CLEAN_BLOCKS || _poor >= POOR_BLOCKS;
        if (_short >= SHORT_BLOCKS) {
            _goneWait = GONE_BLOCKS;
            _shortDb = _short == SHORT_BLOCKS ? _w.db : std::max(_shortDb, _w.db);
            _shortDigit = _digit;
        } else if (_goneWait > 0) {
            _goneWait--;
            if (_newestDb() < _shortDb - GONE_DB) {
                sure = true;
                _digit = _shortDigit;
            }
        }
        const char r = sure ? "123A456B789C*0#D"[_digit] : 0;
        if (_w.digit < 0)
            _digit = -1;
        return r;
    }

private:

    static const unsigned N = 160;

    // The parts of the power that are in the two tones, and for how many blocks (the 
    // first one is 20 ms, the others add 5 ms each)
    static constexpr float CLEAN = 0.92f, POOR = 0.70f, SHORT = 0.90f;
    static const unsigned CLEAN_BLOCKS = 5, POOR_BLOCKS = 17, SHORT_BLOCKS = 2;
    // Gone: the newest block is this much quieter, within this many blocks
    static constexpr float GONE_DB = 25;
    static const unsigned GONE_BLOCKS = 8;
    // The frequencies are right within 2.5% (1.5%, and what noise does to it)
    static constexpr float MAX_OFF = 0.025f;
    static constexpr float MAX_STEP_DB = 3;

    struct Window {
        int digit = -1;
        // The part of the power that is in the tones, how far off their frequencies
        // are, and how much their levels changed in 10 ms
        float part = 0, off = 1, stepDb = 99;
        float db = -120;
    };

    void _count(unsigned& n, bool same, float part) const {
        if (_w.digit < 0 || _w.part < part)
            n = 0;
        // (10 ms back has to be in the same tone to compare with it)
        else if (!same || (n >= 2 && _w.off > MAX_OFF) || (n >= 4 && _w.stepDb > MAX_STEP_DB))
            n = 1;
        else
            n++;
    }

    static float _hz(unsigned i) {
        static const float HZ[8] = { 697, 770, 852, 941, 1209, 1336, 1477, 1633 };
        return HZ[i];
    }

    /** The power at a frequency (Goertzel), and the phase if it is wanted */
    float _power(float hz, float* phase = nullptr) const {
        const float w = TWO_PI * hz / 8000.0f, c = std::cos(w);
        float a = 0, b = 0;
        for (unsigned i = 0; i < N; i++) {
            const float r = 2.0f * c * a - b + _x[i];
            b = a;
            a = r;
        }
        const float re = a - b * c, im = b * std::sin(w);
        if (phase)
            *phase = std::atan2(im, re);
        return (re * re + im * im) * 2.0f / (float)(N * N);
    }

    static float _wrap(float a) { return std::remainder(a, TWO_PI); }

    /** The level of the newest block alone (the window takes 20 ms to follow) */
    float _newestDb() const {
        float sum = 1e-12f;
        for (unsigned i = N - BLOCK; i < N; i++)
            sum += _x[i] * _x[i] / (float)BLOCK;
        return 10.0f * std::log10(sum);
    }

    void _analyze() {
        _w = Window();
        float total = 0;
        for (unsigned i = 0; i < N; i++)
            total += _x[i] * _x[i];
        total /= (float)N;
        float* power = _powers[_slot];
        float* phase = _phases[_slot];
        // -50 dB
        if (total < 1e-5f) {
            if (total > 1e-12f)
                _w.db = 10.0f * std::log10(total);
            std::fill(power, power + 8, 0.0f);
            std::fill(phase, phase + 8, 0.0f);
            return;
        }
        _w.db = 10.0f * std::log10(total);
        for (unsigned i = 0; i < 8; i++)
            power[i] = _power(_hz(i), phase + i);
        const unsigned l = std::max_element(power, power + 4) - power;
        const unsigned h = std::max_element(power + 4, power + 8) - power;
        // (a tone may be off by 1.5%, which this window can tell apart a little)
        float low = power[l], high = power[h];
        for (const float f : { 0.985f, 1.015f }) {
            low = std::max(low, _power(_hz(l) * f));
            high = std::max(high, _power(_hz(h) * f));
        }
        // The high tone up to 10 dB over the low one, or 12 dB under it
        if (high > low * 10.0f || low > high * 15.85f)
            return;
        // The others are at least 8 dB down
        for (unsigned i = 0; i < 8; i++)
            if (i != l && i != h && power[i] > (i < 4 ? low : high) * 0.16f)
                return;
        _w.digit = (int)(l * 4 + h - 4);
        _w.part = (low + high) / total;
        // Against the window of 10 ms before
        const unsigned before = (_slot + 1) % 3;
        _w.off = 0;
        _w.stepDb = 0;
        for (const unsigned i : { l, h }) {
            const float turn = TWO_PI * _hz(i) * 0.01f;
            _w.off = std::max(_w.off, 
                std::abs(_wrap(phase[i] - _phases[before][i] - turn)) / turn);
            _w.stepDb = std::max(_w.stepDb, 
                std::abs(10.0f * std::log10((power[i] + 1e-12f) / (_powers[before][i] + 1e-12f))));
        }
    }

    static constexpr float TWO_PI = 6.2831853f;

    float _x[N] = { };
    // Of the last three windows
    float _powers[3][8] = { }, _phases[3][8] = { };
    unsigned _slot = 0;
    Window _w;
    int _digit = -1;
    unsigned _clean = 0, _poor = 0, _short = 0;
    unsigned _goneWait = 0;
    float _shortDb = -120;
    int _shortDigit = 0;
};

    }
}
