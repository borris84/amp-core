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
#include <array>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstring>
#include <deque>
#include <vector>

namespace kc1fsz {
    namespace amp {

/**
 * Hears that a caller sends nothing but noise: an open squelch (with a radio's filters or
 * without), hash, or the buzz of the mains (50 or 60 Hz and its harmonics). 8K audio, 20 ms
 * at a time.
 *
 * What these have in common is that they are steady: in each part of the spectrum the level
 * is the same from one tenth of a second to the next. A voice never is, also not one 
 * with noise behind it. So it's noise if it is, for the whole period:
 *
 * - steady,
 * - loud enough to matter (a pause with a little hum or hiss is OK), and 
 * - spread over a lot of the spectrum, or the harmonics of 50 or 60 Hz. (A test tone or a 
 *   courtesy tone is steady too, but has only a few lines.)
 *
 * When there was a voice in the same transmission it has to go on for AFTER_VOICE_MS more, 
 * and be no more than 12 dB under the loudest of the voice: that can be somebody who is thinking.
 *
 * In 10.5 hours of recorded speech (LibriSpeech dev-clean and dev-other), cut in transmissions
 * of 20 s, none was taken for noise, also not with noise 5 dB under it. With noise as loud as 
 * the voice it was one in ten. (tests/noise-detector-test.cpp does this with files of speech.)
 */
class NoiseDetector {
public:

    static const unsigned BLOCK = 160;
    enum class Kind { NONE, HASH, BUZZ };

    /** @param minDb The least level (RMS, dBFS) that is taken for noise. */
    void setLimits(unsigned periodMs, float minDb) {
        _periodMs = std::max(periodMs, 1000u);
        _minDb = minDb;
        reset();
    }
    /** For a new transmission */
    void reset() {
        _fill = 0;
        _segments.clear();
        _long.clear();
        _steadyMs = 0;
        _linesWait = 0;
        _voiceDb = -120;
        _turns = 0;
        _rising = false;
        _extreme = 0;
        _haveExtreme = false;
    }

    /** @return What it is, from the moment that it has gone on for the period */
    Kind process(const int16_t* block) {
        for (unsigned i = 0; i < BLOCK; i++)
            _seg[_fill++] = (float)block[i] / 32768.0f;
        if (_fill < SEGMENT)
            return Kind::NONE;
        _fill = 0;
        return _segment();
    }

    // What the last window was like (for the tests)
    struct Measure { float db = -120, spread = 99, peak = 99; unsigned cells = 0, lines = 0; float comb = 0; };
    const Measure& measure() const { return _m; }

    static const unsigned AFTER_VOICE_MS = 3000;

private:

    // A tenth of a second: a whole number of periods of both 50 and 60 Hz
    static const unsigned SEGMENT = 800, SEGMENT_MS = 100;
    static const unsigned BANDS = 9;
    static const unsigned LONG_FFT = 16384;

    // The levels of a band vary by less than this (dB, standard deviation, the mean of 
    // the bands that matter)
    static constexpr float MAX_SPREAD = 2.3f;
    // And none is this much over the mean of its band: that is a voice in the noise
    static constexpr float MAX_PEAK = 4.5f;
    // Half of the power is in at least this many pieces of 5 Hz
    static const unsigned MIN_CELLS = 20;
    // Or this part of it is in the harmonics, and at least so many of them count
    static constexpr float MIN_COMB = 0.6f;
    static const unsigned MIN_LINES = 3;
    static constexpr float VOICE_MARGIN_DB = 12;

    struct Segment { std::array<float, BANDS> power; float db; };

    static void _fft(std::vector<std::complex<float>>& a) {
        const size_t n = a.size();
        for (size_t i = 1, j = 0; i < n; i++) {
            size_t bit = n >> 1;
            for (; j & bit; bit >>= 1)
                j ^= bit;
            j ^= bit;
            if (i < j)
                std::swap(a[i], a[j]);
        }
        for (size_t len = 2; len <= n; len <<= 1) {
            const std::complex<double> step = std::polar(1.0, -2.0 * 3.141592653589793 / (double)len);
            std::complex<double> w = 1;
            for (size_t k = 0; k < len / 2; k++, w *= step) {
                const std::complex<float> f((float)w.real(), (float)w.imag());
                for (size_t i = k; i < n; i += len) {
                    const std::complex<float> u = a[i], v = a[i + len / 2] * f;
                    a[i] = u + v;
                    a[i + len / 2] = u - v;
                }
            }
        }
    }
    static float _hann(size_t i, size_t n) { 
        return 0.5f - 0.5f * std::cos(6.2831853f * ((float)i + 0.5f) / (float)n); }

    unsigned _window() const { return std::min(_periodMs, 2000u) / SEGMENT_MS; }

    Kind _segment() {
        static const float EDGE[BANDS + 1] = { 40, 200, 400, 700, 1000, 1400, 1800, 2300, 2800, 3600 };
        Segment s;
        float total = 1e-12f;
        for (float x : _seg)
            total += x * x / (float)SEGMENT;
        s.db = 10.0f * std::log10(total);
        std::vector<std::complex<float>> a(1024);
        for (unsigned i = 0; i < SEGMENT; i++)
            a[i] = _seg[i] * _hann(i, SEGMENT);
        _fft(a);
        s.power.fill(1e-9f);
        for (unsigned i = 1, b = 0; i < 512; i++) {
            const float hz = (float)i * 8000.0f / 1024.0f;
            while (b < BANDS && hz >= EDGE[b + 1])
                b++;
            if (b == BANDS)
                break;
            if (hz >= EDGE[0])
                s.power[b] += std::norm(a[i]);
        }
        _voice(s.db);
        _segments.push_back(s);
        _long.insert(_long.end(), _seg, _seg + SEGMENT);
        const unsigned w = _window();
        if (_segments.size() > w) {
            _segments.pop_front();
            _long.erase(_long.begin(), _long.begin() + SEGMENT);
        }
        if (_segments.size() < w)
            return Kind::NONE;

        _steady();
        if (_m.spread > MAX_SPREAD || _m.peak > MAX_PEAK || _m.db < _minDb) {
            _steadyMs = 0;
            _linesWait = 0;
            return Kind::NONE;
        }
        _steadyMs = _steadyMs ? _steadyMs + SEGMENT_MS : w * SEGMENT_MS;
        const bool voice = _turns >= VOICE_TURNS;
        if (_steadyMs < _periodMs + (voice ? AFTER_VOICE_MS : 0) || 
            (voice && _m.db < _voiceDb - VOICE_MARGIN_DB))
            return Kind::NONE;
        // (this is a lot of work, and something steady that isn't noise can go on for long)
        if (_linesWait > 0) {
            _linesWait--;
            return Kind::NONE;
        }
        _linesWait = LINES_EVERY - 1;
        _lines();
        if (_m.comb >= MIN_COMB && _m.lines >= MIN_LINES)
            return Kind::BUZZ;
        return _m.cells >= MIN_CELLS ? Kind::HASH : Kind::NONE;
    }

    // A voice goes up and down by more than 6 dB, a few times. (Noise that starts after
    // a silence goes up only once.)
    static const unsigned VOICE_TURNS = 4;
    void _voice(float db) {
        db = std::max(db, -60.0f);
        if (!_haveExtreme) {
            _extreme = db;
            _haveExtreme = true;
        } else if (_rising ? db > _extreme : db < _extreme)
            _extreme = db;
        else if (std::abs(db - _extreme) > 6) {
            if (_rising)
                _voiceDb = std::max(_voiceDb, _extreme);
            _rising = !_rising;
            _extreme = db;
            _turns++;
        }
    }

    void _steady() {
        std::array<float, BANDS> mean = { };
        float all = 0, power = 0;
        for (const Segment& s : _segments) {
            for (unsigned b = 0; b < BANDS; b++) {
                mean[b] += s.power[b];
                all += s.power[b];
            }
            power += std::pow(10.0f, s.db / 10.0f);
        }
        const float n = (float)_segments.size();
        _m.db = 10.0f * std::log10(power / n);
        float sum = 0;
        unsigned count = 0;
        // The most that a level is over the mean of its band, but for the first two
        float top[3] = { };
        for (unsigned b = 0; b < BANDS; b++) {
            if (mean[b] < 0.01f * all)
                continue;
            float m = 0, q = 0;
            for (const Segment& s : _segments) {
                const float d = 10.0f * std::log10(s.power[b]);
                m += d;
                q += d * d;
            }
            for (const Segment& s : _segments) {
                float d = 10.0f * std::log10(s.power[b]) - m / n;
                for (float& t : top)
                    if (d > t)
                        std::swap(d, t);
            }
            sum += std::sqrt(std::max(0.0f, q / n - m / n * m / n));
            count++;
        }
        _m.spread = count ? sum / (float)count : 99;
        _m.peak = top[2];
    }

    void _lines() {
        std::vector<std::complex<float>> a(LONG_FFT);
        for (size_t i = 0; i < _long.size(); i++)
            a[i] = _long[i] * _hann(i, _long.size());
        _fft(a);
        const float hz = 8000.0f / (float)LONG_FFT;
        std::vector<float> p(LONG_FFT / 2);
        float total = 1e-12f;
        for (unsigned i = (unsigned)(40 / hz); i < p.size(); i++)
            total += p[i] = std::norm(a[i]);
        // How much of the spectrum half of the power is in
        std::vector<float> cells;
        const unsigned c = (unsigned)(5 / hz);
        for (unsigned i = 0; i + c <= p.size(); i += c) {
            float s = 0;
            for (unsigned k = 0; k < c; k++)
                s += p[i + k];
            cells.push_back(s);
        }
        std::sort(cells.rbegin(), cells.rend());
        float s = 0;
        _m.cells = 0;
        while (_m.cells < cells.size() && s < total / 2)
            s += cells[_m.cells++];
        // The harmonics of the mains (which is right within 0.3%). A window of 2 s shows a
        // line as 2 Hz wide.
        const float half = 2000.0f * 8.0f / (float)_long.size() * 1.5f;
        _m.comb = 0;
        _m.lines = 0;
        for (const float mains : { 50.0f, 60.0f })
            for (float off = -0.003f; off <= 0.0031f; off += 0.0005f) {
                const float f0 = mains * (1 + off);
                float comb = 0;
                unsigned lines = 0;
                for (unsigned h = 1; (float)h * f0 < 3900; h++) {
                    float l = 0;
                    for (unsigned i = (unsigned)std::lround(((float)h * f0 - half) / hz); 
                        i <= (unsigned)std::lround(((float)h * f0 + half) / hz); i++)
                        l += p[i];
                    comb += l;
                    if (l > 0.01f * total)
                        lines++;
                }
                if (comb / total > _m.comb) {
                    _m.comb = comb / total;
                    _m.lines = lines;
                }
            }
    }

    unsigned _periodMs = 2000;
    float _minDb = -36;
    float _seg[SEGMENT] = { };
    unsigned _fill = 0;
    std::deque<Segment> _segments;
    // The audio of the same segments
    std::vector<float> _long;
    unsigned _steadyMs = 0;
    // Segments until the lines are looked at again
    static const unsigned LINES_EVERY = 5;
    unsigned _linesWait = 0;
    Measure _m;
    float _voiceDb = -120, _extreme = 0;
    unsigned _turns = 0;
    bool _rising = false, _haveExtreme = false;
};

    }
}
