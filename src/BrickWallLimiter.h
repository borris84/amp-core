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

#include <cstdint>
#include <cmath>
#include <cstring>
#include <vector>
#include <algorithm>

namespace kc1fsz {
    namespace amp {

/**
 * A look-ahead brick wall limiter. No output sample will exceed the ceiling,
 * which defaults to -0.1 dBFS.
 *
 * The audio is delayed by the look-ahead (2ms at 48K, or as asked for). The gain needed to keep each
 * sample under the ceiling is spread over the look-ahead window (minimum, then
 * a moving average) so that the gain comes down smoothly before the peak 
 * arrives, rather than clipping it. Gain recovers slowly (release) to avoid 
 * pumping. Channels can be linked so that the image doesn't shift.
 *
 * The final clamp is a safety net only, the gain stage alone is enough to 
 * keep the peaks under the ceiling.
 */
class BrickWallLimiter {
public:

    static constexpr unsigned LOOKAHEAD = 96;   // 2ms at 48k

    /**
     * @param lookahead In samples (at least 1).
     */
    BrickWallLimiter(unsigned channels, float ceilingDb = -0.1f, 
        float releaseMs = 100.0f, unsigned sampleRate = 48000, unsigned lookahead = LOOKAHEAD)
    :   _channels(channels),
        _look(std::max(1u, lookahead)),
        // Rounded down to a whole sample value so that int16 output can't pass it
        _ceiling(std::floor(32768.0f * std::pow(10.0f, ceilingDb / 20.0f))),
        _releaseStep(1.0f / (releaseMs * 0.001f * (float)sampleRate)),
        _delay(channels, std::vector<float>(_look, 0.0f)),
        _req(2 * _look, 1.0f),
        _min(_look, 1.0f) {
    }

    unsigned getLatencySamples() const { return _look; }

    /** Back to where it started: nothing held, no gain reduction. */
    void reset() {
        for (auto& d : _delay)
            std::fill(d.begin(), d.end(), 0.0f);
        std::fill(_req.begin(), _req.end(), 1.0f);
        std::fill(_min.begin(), _min.end(), 1.0f);
        _n = 0;
        _rp = _dp = 0;
        _gain = 1.0f;
        _sinceOver = 2 * _look + 1;
    }

    /** Processes int16 samples in place (one channel). */
    void process(int16_t* x, unsigned n) {
        float buf[256];
        float* ch[1] = { buf };
        while (n > 0) {
            const unsigned k = std::min(n, 256u);
            for (unsigned i = 0; i < k; i++)
                buf[i] = x[i];
            process(ch, k);
            for (unsigned i = 0; i < k; i++)
                x[i] = (int16_t)std::lround(buf[i]);
            x += k;
            n -= k;
        }
    }

    /** @returns The largest absolute sample value that can come out. */
    float getCeiling() const { return _ceiling; }

    /** @returns The lowest gain applied since the last call (1.0 = none). */
    float takeMinGain() { float g = _minGain; _minGain = 1.0f; return g; }

    /**
     * Processes in place. Samples are in int16 units but may be outside of
     * the int16 range on the way in.
     *
     * @param ch One pointer per channel.
     */
    void process(float* const* ch, unsigned n) {
        // The usual case, quickly: one channel, nothing over the ceiling in this
        // block or still in the windows, no release going on. Then the block 
        // only moves _look samples later (exactly what the loop below does then).
        if (_channels == 1 && n >= _look && _sinceOver > 2 * _look && _gain == 1.0f) {
            float* x = ch[0];
            bool over = false;
            for (unsigned i = 0; i < n && !over; i++)
                over = std::fabs(x[i]) > _ceiling;
            if (!over) {
                std::vector<float>& dl = _delay[0];
                // The last _look samples go into the delay line (oldest at 0);
                // what was in it comes out first
                float held[512];
                float* tail = _look <= 512 ? held : nullptr;
                std::vector<float> big;
                if (!tail) { big.resize(_look); tail = big.data(); }
                std::copy(x + n - _look, x + n, tail);
                std::memmove(x + _look, x, (n - _look) * sizeof(float));
                for (unsigned j = 0; j < _look; j++)
                    x[j] = dl[(_dp + j) % _look];
                std::copy(tail, tail + _look, dl.begin());
                _dp = 0;
                _rp = (unsigned)((_rp + n) % (2 * _look));
                _n += n;
                // (_req and _min are all 1 already)
                return;
            }
        }
        for (unsigned i = 0; i < n; i++) {
            // The loudest channel sets the gain
            float peak = 0;
            for (unsigned c = 0; c < _channels; c++)
                peak = std::max(peak, std::fabs(ch[c][i]));
            const float r = peak > _ceiling ? _ceiling / peak : 1.0f;
            _req[_rp] = r;
            if (r < 1.0f)
                _sinceOver = 0;
            else if (_sinceOver <= 2 * _look)
                _sinceOver++;
            // The output sample is _look behind the input
            if (_n >= _look && _sinceOver > 2 * _look && _gain == 1.0f) {
                // Nothing over the ceiling in either window, and no release
                // going on: the gain stays at 1 (the same as below, quicker)
                // ((_n - _look) % _look is _dp)
                _min[_dp] = 1.0f;
            }
            else if (_n >= _look) {
                const uint64_t k = _n - _look;
                // Lowest requirement from k to now
                float m = 1.0f;
                for (uint64_t j = k; j <= _n; j++)
                    m = std::min(m, _req[j % (2 * _look)]);
                _min[_dp] = m;
                // Smooth over the last _look minimums. Each of these 
                // covers sample k so the average can't be above the 
                // requirement for k.
                float sum = 0;
                for (unsigned j = 0; j < _look; j++)
                    sum += _min[j];
                float g = sum / (float)_look;
                // Release
                g = std::min(g, _gain + _releaseStep);
                _gain = g;
                _minGain = std::min(_minGain, g);
            }
            // Delay line
            const unsigned d = _dp;
            for (unsigned c = 0; c < _channels; c++) {
                const float delayed = _delay[c][d];
                _delay[c][d] = ch[c][i];
                float y = delayed * _gain;
                ch[c][i] = std::max(-_ceiling, std::min(_ceiling, y));
            }
            _n++;
            if (++_rp == 2 * _look) _rp = 0;
            if (++_dp == _look) _dp = 0;
        }
    }

private:

    const unsigned _channels;
    const unsigned _look;
    const float _ceiling;
    const float _releaseStep;
    std::vector<std::vector<float>> _delay;
    // Gain requirement for the last 2 * LOOKAHEAD input samples
    std::vector<float> _req;
    // Windowed minimum for the last LOOKAHEAD output samples
    std::vector<float> _min;
    uint64_t _n = 0;
    // _n % (2 * _look) and _n % _look, kept as they go
    unsigned _rp = 0, _dp = 0;
    float _gain = 1.0f;
    // Input samples since the last one over the ceiling (counted up to 2 * _look + 1)
    unsigned _sinceOver = 0xffffffffu;
    float _minGain = 1.0f;
};

    }
}
