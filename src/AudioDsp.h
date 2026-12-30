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
#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <vector>

/*
The parts of the audio processing, for one channel at 48K. A sample of 1.0 is full scale.

This follows USBRadioPlus by Chris Peterson and contributors (GPL-2.0-or-later, its AGC is MIT,
https://github.com/cpeter1207/USBRadioPlus), which runs these FFmpeg filters (LGPL-2.1-or-later):
acompressor, sidechaincompress, sidechaingate (these three came from Calf), adynamicequalizer, 
acrossover, bass, treble and equalizer. The formulas are the same, so the same settings do the 
same thing. The peak limiter is our own.
*/
namespace kc1fsz {
    namespace amp {
        namespace dsp {

constexpr double RATE = 48000.0;
constexpr double PI_D = 3.14159265358979323846;

inline double dbToLin(double db) { return std::pow(10.0, db / 20.0); }
inline double linToDb(double lin) { return 20.0 * std::log10(std::max(lin, 1e-10)); }

/** A second order filter. Its settings can change while it runs. */
struct Biquad {

    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
    double z1 = 0, z2 = 0;

    double process(double x) {
        const double y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return y;
    }
    void process(double* x, unsigned n) {
        for (unsigned i = 0; i < n; i++)
            x[i] = process(x[i]);
        // (very small numbers take some processors long)
        if (std::fabs(z1) < 1e-25) z1 = 0;
        if (std::fabs(z2) < 1e-25) z2 = 0;
    }
    void reset() { z1 = z2 = 0; }

    void set(double nb0, double nb1, double nb2, double a0, double na1, double na2) {
        b0 = nb0 / a0; b1 = nb1 / a0; b2 = nb2 / a0; a1 = na1 / a0; a2 = na2 / a0;
    }

    void lowpass(double hz, double q) {
        const double w = 2 * PI_D * hz / RATE, c = std::cos(w), al = std::sin(w) / (2 * q);
        set((1 - c) / 2, 1 - c, (1 - c) / 2, 1 + al, -2 * c, 1 - al);
    }
    void highpass(double hz, double q) {
        const double w = 2 * PI_D * hz / RATE, c = std::cos(w), al = std::sin(w) / (2 * q);
        set((1 + c) / 2, -1 - c, (1 + c) / 2, 1 + al, -2 * c, 1 - al);
    }
    void allpass(double hz, double q) {
        const double w = 2 * PI_D * hz / RATE, c = std::cos(w), al = std::sin(w) / (2 * q);
        set(1 - al, -2 * c, 1 + al, 1 + al, -2 * c, 1 - al);
    }
    void notch(double hz, double widthHz) {
        const double w = 2 * PI_D * hz / RATE, c = std::cos(w), al = std::sin(w) / (2 * hz / widthHz);
        set(1, -2 * c, 1, 1 + al, -2 * c, 1 - al);
    }
    void bell(double hz, double octaves, double db) {
        const double a = std::pow(10.0, db / 40), w = 2 * PI_D * hz / RATE, c = std::cos(w);
        const double al = std::sin(w) * std::sinh(std::log(2.0) / 2 * octaves * w / std::sin(w));
        set(1 + al * a, -2 * c, 1 - al * a, 1 + al / a, -2 * c, 1 - al / a);
    }
    void shelf(bool high, double hz, double slope, double db) {
        const double a = std::pow(10.0, db / 40), w = 2 * PI_D * hz / RATE;
        const double c = (high ? -1 : 1) * std::cos(w);
        const double al = std::sin(w) / 2 * std::sqrt((a + 1 / a) * (1 / slope - 1) + 2);
        // (FFmpeg's, a little steeper than the usual 2 * sqrt(a))
        const double be = std::sqrt(2 * a) * al, s = high ? -1 : 1;
        set(a * ((a + 1) - (a - 1) * c + be), s * 2 * a * ((a - 1) - (a + 1) * c), 
            a * ((a + 1) - (a - 1) * c - be), (a + 1) + (a - 1) * c + be, 
            s * -2 * ((a - 1) + (a + 1) * c), (a + 1) + (a - 1) * c - be);
    }
};

/** A steep low-pass or high-pass: Linkwitz-Riley, 120 dB an octave (-6 dB at its frequency). */
class SteepFilter {
public:
    void set(bool high, double hz) {
        for (unsigned i = 0; i < SECTIONS; i++) {
            // The five sections of a tenth order Butterworth filter, twice
            const double q = 1 / (2 * std::cos(PI_D * (2 * (i % 5) + 1) / 20));
            if (high) _f[i].highpass(hz, q); else _f[i].lowpass(hz, q);
        }
    }
    void process(double* x, unsigned n) { for (Biquad& f : _f) f.process(x, n); }
    void reset() { for (Biquad& f : _f) f.reset(); }
private:
    static constexpr unsigned SECTIONS = 10;
    Biquad _f[SECTIONS];
};

/** 6 dB an octave from a corner frequency on, 0 dB at 1 kHz. */
class Emphasis {
public:
    void set(bool pre, double cornerHz) {
        const double pole = std::exp(-2 * PI_D * cornerHz / RATE);
        const double at1k = std::sqrt(1 + pole * pole - 2 * pole * std::cos(2 * PI_D * 1000 / RATE));
        if (pre) _f.set(1 / at1k, -pole / at1k, 0, 1, 0, 0);
        else _f.set(at1k, 0, 0, 1, -pole, 0);
    }
    void process(double* x, unsigned n) { _f.process(x, n); }
    void reset() { _f.reset(); }
private:
    Biquad _f;
};

/** Splits into three bands that add up to the original again (24 dB an octave). */
class Crossover {
public:
    static constexpr unsigned MAX = 960;
    double low[MAX], mid[MAX], high[MAX];

    void set(double hz1, double hz2) {
        const double q = std::sqrt(0.5);
        for (unsigned i = 0; i < 2; i++) {
            _lp1[i].lowpass(hz1, q); _hp1[i].highpass(hz1, q);
            _lp2[i].lowpass(hz2, q); _hp2[i].highpass(hz2, q);
        }
        _ap.allpass(hz2, q);
    }
    void split(const double* x, unsigned n) {
        std::copy(x, x + n, low);
        std::copy(x, x + n, mid);
        for (Biquad& f : _lp1) f.process(low, n);
        _ap.process(low, n);
        for (Biquad& f : _hp1) f.process(mid, n);
        std::copy(mid, mid + n, high);
        for (Biquad& f : _hp2) f.process(high, n);
        for (Biquad& f : _lp2) f.process(mid, n);
    }
    void reset() { 
        for (unsigned i = 0; i < 2; i++) { _lp1[i].reset(); _hp1[i].reset(); _lp2[i].reset(); _hp2[i].reset(); }
        _ap.reset();
    }
private:
    Biquad _lp1[2], _hp1[2], _lp2[2], _hp2[2], _ap;
};

inline double hermite(double x, double x0, double x1, double p0, double p1, double m0, double m1) {
    const double width = x1 - x0, t = (x - x0) / width;
    m0 *= width;
    m1 *= width;
    const double c2 = -3 * p0 - 2 * m0 + 3 * p1 - m1, c3 = 2 * p0 + m0 - 2 * p1 + m1;
    return ((c3 * t + c2) * t + m0) * t + p0;
}

/** Follows the level (power, for RMS) of its detector. */
struct Follower {
    double attack = 1, release = 1, level = 0;
    void times(double attackMs, double releaseMs) {
        attack = std::min(1.0, 1 / (attackMs * RATE / 4000));
        release = std::min(1.0, 1 / (releaseMs * RATE / 4000));
    }
    void add(double v) { 
        level += (v - level) * (v > level ? attack : release); 
        if (level < 1e-25) level = 0;
    }
    /** As if there had been silence for a time */
    void gap(uint32_t ms) { level *= std::pow(1 - release, std::min(ms, 60000u) * RATE / 1000); }
};

/** Turns down what is over a threshold (a compressor, or with a high ratio a limiter). */
class Compressor {
public:
    void set(double thresholdDb, double ratio, double kneeDb, double attackMs, double releaseMs, bool rms) {
        const double knee = std::clamp(dbToLin(kneeDb), 1.0, 8.0), half = std::log(knee) / 2;
        _ratio = ratio;
        _rms = rms;
        _knee = knee > 1.0;
        _thres = std::log(dbToLin(thresholdDb));
        _start = _thres - half;
        _stop = _thres + half;
        _stopOut = half / ratio + _thres;
        _from = std::exp(_start * (rms ? 2 : 1));
        _f.times(attackMs, releaseMs);
    }
    /** @param detector What the level is taken from. @returns The gain */
    double gain(double detector) {
        const double a = std::fabs(detector);
        _f.add(_rms ? a * a : a);
        if (_f.level <= _from)
            return 1;
        const double slope = std::log(_f.level) * (_rms ? 0.5 : 1.0);
        const double out = _knee && slope < _stop ? 
            hermite(slope, _start, _stop, _start, _stopOut, 1.0, 1 / _ratio) : (slope - _thres) / _ratio + _thres;
        const double g = std::exp(out - slope);
        lowest = std::min(lowest, g);
        return g;
    }
    void gap(uint32_t ms) { _f.gap(ms); }
    double lowest = 1;
private:
    double _ratio = 1, _thres = 0, _start = 0, _stop = 0, _stopOut = 0, _from = 1;
    bool _rms = true, _knee = true;
    Follower _f;
};

/** Turns down what is under a threshold (background noise between words). */
class Expander {
public:
    void set(double thresholdDb, double ratio, double maxDb, double attackMs, double releaseMs) {
        // (its threshold and knee are of the power)
        const double half = std::log(2.828427) / 2;
        _ratio = ratio;
        _range = dbToLin(-maxDb);
        _thres = 2 * std::log(dbToLin(thresholdDb));
        _start = _thres - half;
        _stop = _thres + half;
        _under = std::exp(_stop);
        _f.times(attackMs, releaseMs);
    }
    double gain(double detector) {
        _f.add(detector * detector);
        if (_f.level >= _under)
            return 1;
        double g = _range;
        if (_f.level > 0) {
            const double slope = std::log(_f.level);
            const double out = slope > _start ?
                hermite(slope, _start, _stop, (_start - _thres) * _ratio + _thres, _stop, _ratio, 1.0) :
                (slope - _thres) * _ratio + _thres;
            g = std::max(_range, std::exp(out - slope));
        }
        lowest = std::min(lowest, g);
        return g;
    }
    void gap(uint32_t ms) { _f.gap(ms); }
    double lowest = 1;
private:
    double _ratio = 1, _range = 1, _thres = 0, _start = 0, _stop = 0, _under = 0;
    Follower _f;
};

/** Turns down a band around a frequency while there is much in it (sibilance). */
class Deesser {
public:
    void set(double hz, double octaves, double thresholdDb, double ratio, double maxDb, 
        double attackMs, double releaseMs) {
        const double r = std::pow(2.0, octaves);
        _k = (r - 1) / std::sqrt(r);
        _g = std::tan(PI_D * hz / RATE);
        _threshold = thresholdDb;
        _ratio = ratio;
        // (the gain of the band is the square of the one that is worked out here)
        _range = std::max(1.0, maxDb / 2);
        _attack = 1 - std::exp(-1000 / (attackMs * RATE));
        _release = 1 - std::exp(-1000 / (releaseMs * RATE));
        _coefficients(_da, _k);
        _coefficients(_fa, _k / _gain);
    }
    double process(double x) {
        const double d = std::fabs(_k * _svf(x, _da, _ds));
        _level += (d - _level) * (d > _level ? _attack : _release);
        double want = 1;
        if (_level > _from()) {
            const double cut = std::clamp((linToDb(_level) - _threshold) * _ratio, 0.0, _range);
            want = dbToLin(-cut);
        }
        const double next = _gain + (want - _gain) * (want > _gain ? _attack : _release) * 0.25;
        if (next != _gain) {
            _gain = next;
            _coefficients(_fa, _k / _gain);
            lowest = std::min(lowest, _gain * _gain);
        }
        return x + _k / _gain * (_gain * _gain - 1) * _svf(x, _fa, _fs);
    }
    void reset() { _ds[0] = _ds[1] = _fs[0] = _fs[1] = 0; _level = 0; }
    double lowest = 1;
private:
    double _from() const { return _fromLin; }
    void _coefficients(double* a, double k) {
        a[0] = 1 / (1 + _g * (_g + k));
        a[1] = _g * a[0];
        a[2] = _g * a[1];
        _fromLin = dbToLin(_threshold);
    }
    static double _svf(double x, const double* a, double* s) {
        const double v3 = x - s[1];
        const double v1 = a[0] * s[0] + a[1] * v3;
        const double v2 = s[1] + a[1] * s[0] + a[2] * v3;
        s[0] = 2 * v1 - s[0];
        s[1] = 2 * v2 - s[1];
        return v1;
    }
    double _k = 1, _g = 0, _threshold = 0, _fromLin = 1, _ratio = 1, _range = 1, _attack = 1, _release = 1;
    double _da[3] = { 0 }, _fa[3] = { 0 }, _ds[2] = { 0 }, _fs[2] = { 0 };
    double _level = 0, _gain = 1;
};

/** Loudness as in ITU-R BS.1770: of the last 100 ms to 3 s, and of a whole transmission. */
class LoudnessMeter {
public:
    static constexpr unsigned PART = 4800, PARTS = 30;

    LoudnessMeter() { 
        _shelf.set(1.53512485958697, -2.69169618940638, 1.19839281085285, 1, -1.69065929318241, 0.73248077421585);
        _high.set(1, -2, 1, 1, -1.99004745483398, 0.99007225036621);
    }
    /** @returns True when 100 ms more are in it */
    bool add(double x) {
        const double y = _high.process(_shelf.process(x));
        _sum += y * y;
        if (++_n < PART)
            return false;
        _push(_sum / PART);
        _sum = 0;
        _n = 0;
        return true;
    }
    void gap(uint32_t ms) { 
        for (unsigned i = std::min(ms / 100, PARTS); i > 0; i--)
            _push(0);
        _shelf.reset();
        _high.reset();
    }
    /** LUFS */
    double window(unsigned ms) const {
        const unsigned count = std::clamp((ms + 50) / 100, 1u, PARTS);
        double sum = 0;
        for (unsigned i = 1; i <= count; i++)
            sum += _parts[(_next + PARTS - i) % PARTS];
        return _lufs(sum / count);
    }
    void startWhole() { _whole.clear(); _wholeParts = 0; }
    /** The gated loudness since startWhole(), or -200 */
    double whole() const {
        double sum = 0;
        unsigned count = 0;
        for (float e : _whole) if (e > ABSOLUTE_GATE) { sum += e; count++; }
        if (!count)
            return -200;
        const double relative = sum / count / 10;
        sum = 0;
        count = 0;
        for (float e : _whole) if (e > ABSOLUTE_GATE && e > relative) { sum += e; count++; }
        return count ? _lufs(sum / count) : -200;
    }
private:
    // (-70 LUFS)
    static constexpr double ABSOLUTE_GATE = 1.1724653e-7;
    static double _lufs(double e) { return e > 1e-20 ? -0.691 + 10 * std::log10(e) : -200; }
    void _push(double e) {
        _parts[_next] = e;
        _next = (_next + 1) % PARTS;
        // (up to 5 minutes)
        if (++_wholeParts >= 4 && _whole.size() < 3000) {
            double sum = 0;
            for (unsigned i = 1; i <= 4; i++)
                sum += _parts[(_next + PARTS - i) % PARTS];
            _whole.push_back((float)(sum / 4));
        }
    }
    Biquad _shelf, _high;
    double _sum = 0;
    unsigned _n = 0, _next = 0, _wholeParts = 0;
    double _parts[PARTS] = { 0 };
    std::vector<float> _whole;
};

/** Brings speech slowly to a loudness. While nobody talks its gain stays where it is. */
class Agc {
public:
    struct Settings {
        double targetLufs, windowMs, upDbPerSec, downDbPerSec, maxGainDb, maxCutDb, activityDb, 
            hysteresisDb, holdMs, deadbandDb;
    };
    void set(const Settings& s) {
        if (s.windowMs != _s.windowMs) {
            _acquire = (unsigned)(s.windowMs * RATE / 1000);
            _lufs = -200;
        }
        _s = s;
        _open = std::pow(10.0, s.activityDb / 10);
        _close = std::pow(10.0, (s.activityDb - s.hysteresisDb) / 10);
        _db = std::clamp(_db, -s.maxCutDb, s.maxGainDb);
        _to = _gain = dbToLin(_db);
        _left = 0;
        _held = 0;
    }
    double process(double x) {
        _power = std::max(1e-30, _power + FAST * (x * x - _power));
        if (_active && _power < _close) {
            _active = false;
            _held = 0;
            _left = 0;
            _db = linToDb(_gain);
        } 
        else if (!_active && _power >= _open)
            _active = true;
        if (_acquire > 0)
            _acquire--;
        if (_meter.add(_active ? x : 0) && _acquire == 0)
            _lufs = _meter.window((unsigned)_s.windowMs);
        if (++_n == STEP) {
            _n = 0;
            _step();
        }
        if (_left > 0) {
            _gain += _by;
            if (--_left == 0)
                _gain = _to;
        }
        return x * _gain;
    }
    void gap(uint32_t ms) { 
        _meter.gap(ms); 
        _active = false; 
        _held = 0;
        _left = 0;
        _db = linToDb(_gain);
        _power = 0;
    }
    double gainDb() const { return _db; }
private:
    // The gain is worked out every 1 ms
    static constexpr unsigned STEP = 48;
    static constexpr double FAST = 0.0020811641;    // 10 ms
    void _step() {
        if (!_active) {
            _held = 0;
            return;
        }
        if (_lufs < -190)
            return;
        double want = _s.targetLufs - _lufs;
        const double off = want - _db;
        want = std::clamp(want, -_s.maxCutDb, _s.maxGainDb);
        double change = 0;
        if (off < -_s.deadbandDb) {
            _held = 0;
            change = std::max(want - _db, -_s.downDbPerSec / 1000);
        } 
        else if (off > _s.deadbandDb) {
            _held = std::min(_held + 1, _s.holdMs);
            if (_held >= _s.holdMs)
                change = std::min(want - _db, _s.upDbPerSec / 1000);
        } 
        else
            _held = 0;
        _db += change;
        _to = dbToLin(_db);
        _left = STEP;
        _by = (_to - _gain) / STEP;
    }
    Settings _s = {};
    LoudnessMeter _meter;
    double _open = 0, _close = 0, _power = 0, _lufs = -200, _db = 0, _gain = 1, _to = 1, _by = 0, _held = 0;
    unsigned _acquire = 0, _n = 0, _left = 0;
    bool _active = false;
};

/**
 * No sample goes over the ceiling, and with truePeak neither does the wave between the samples 
 * (looked at in four steps). The gain comes down smoothly over the look-ahead, which is also
 * how much later the audio is (0.1 ms more with truePeak).
 */
class PeakLimiter {
public:
    void set(double ceilingDb, double lookMs, double releaseMs, bool truePeak) {
        _ceiling = dbToLin(ceilingDb);
        _release = 1 - std::exp(-1000 / (releaseMs * RATE));
        const unsigned look = std::clamp((unsigned)std::lround(lookMs * RATE / 1000), 1u, 960u);
        if (look != _look || truePeak != _true || _delay.empty()) {
            _look = look;
            _true = truePeak;
            reset();
        }
    }
    unsigned latency() const { return _look + (_true ? HALF : 0); }
    void reset() {
        _delay.assign(latency() + 1, 0.0);
        _min.assign(_look, 1.0);
        _sum = _look;
        _req.assign(_look + 3, { 0, 1.0 });
        _head = _count = 0;
        _dp = _mp = 0;
        _n = 0;
        _gain = 1;
        std::fill(_hist, _hist + 2 * TAPS, 0.0);
        _hp = 0;
    }
    double process(double x) {
        double peak = std::fabs(x);
        if (_true) {
            // The sample HALF ago, and the wave from there to the next one
            _hist[_hp] = _hist[_hp + TAPS] = x;
            _hp = (_hp + 1) % TAPS;
            const double* h = _hist + _hp;
            peak = std::fabs(h[TAPS - 1 - HALF]);
            const auto& t = _table();
            for (unsigned p = 0; p < 3; p++) {
                double y = 0;
                for (unsigned i = 0; i < TAPS; i++)
                    y += h[i] * t.c[p][i];
                peak = std::max(peak, std::fabs(y));
            }
        }
        const double need = peak > _ceiling ? _ceiling / peak : 1.0;
        // The lowest of the last _look + 2 (a queue in which they only go up)
        const unsigned size = (unsigned)_req.size();
        while (_count && _req[(_head + _count - 1) % size].gain >= need)
            _count--;
        _req[(_head + _count++) % size] = { _n, need };
        while (_req[_head].at + _look + 1 < _n) {
            _head = (_head + 1) % size;
            _count--;
        }
        const double low = _req[_head].gain;
        _sum += low - _min[_mp];
        _min[_mp] = low;
        if (++_mp == _look) {
            _mp = 0;
            // (without the rounding errors of all the steps)
            _sum = 0;
            for (double m : _min) _sum += m;
        }
        _n++;
        _gain = std::min(_sum / _look, _gain + (1 - _gain) * _release);
        lowest = std::min(lowest, _gain);
        _delay[_dp] = x;
        if (++_dp == _delay.size()) _dp = 0;
        // (only for rounding: the gain is enough)
        return std::clamp(_delay[_dp] * _gain, -_ceiling, _ceiling);
    }
    double lowest = 1;
private:
    static constexpr unsigned TAPS = 12, HALF = 6;
    struct Table {
        double c[3][TAPS];
        Table() {
            for (unsigned p = 0; p < 3; p++) {
                double sum = 0;
                for (unsigned i = 0; i < TAPS; i++) {
                    // From the sample at TAPS - 1 - HALF
                    const double d = (double)i - (TAPS - 1 - HALF) - (p + 1) / 4.0;
                    c[p][i] = std::sin(PI_D * d) / (PI_D * d) * (0.5 + 0.5 * std::cos(PI_D * d / (HALF + 0.5)));
                    sum += c[p][i];
                }
                for (double& v : c[p]) v /= sum;
            }
        }
    };
    static const Table& _table() { static const Table t; return t; }
    struct Need { uint64_t at; double gain; };
    double _ceiling = 1, _release = 1, _gain = 1, _sum = 0;
    unsigned _look = 0, _head = 0, _count = 0, _dp = 0, _mp = 0, _hp = 0;
    bool _true = false;
    uint64_t _n = 0;
    std::vector<double> _delay, _min;
    std::vector<Need> _req;
    double _hist[2 * TAPS] = { 0 };
};

        }
    }
}
