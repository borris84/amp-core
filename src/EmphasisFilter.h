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
#include <cmath>
#include <cstdint>

#include "AudioDsp.h"
#include "AudioFilter.h"
#include "BrickWallLimiter.h"

namespace kc1fsz {
    namespace amp {

/** What is done to a caller whose radio has the wrong emphasis (the values are those of EmphasisNodes) */
enum class EmphasisKind : unsigned { 
    NONE = 0, 
    // For one that sounds thin and sharp: takes down 6 dB an octave
    DEEMPH = 1, 
    // For one that sounds muffled: adds 6 dB an octave
    PREEMPH = 2 
};

/**
 * De-emphasis or pre-emphasis for a caller: the curves of amp-server's audio processing, 
 * with its default settings (a corner at 300 Hz, 0 dB at 1 kHz, and pre-emphasis is cut above 
 * 5000 Hz). Either can make a part of the sound louder, so there is a limiter after it, the same as there (1 ms).
 */
class EmphasisFilter : public AudioFilter {
public:

    static constexpr double CORNER_HZ = 300;
    static constexpr double CUT_ABOVE_HZ = 5000;

    static constexpr unsigned LATENCY_SAMPLES = 48;

    explicit EmphasisFilter(EmphasisKind kind) : _kind(kind), _limiter(1, -0.2f, 100.0f, 48000, LATENCY_SAMPLES) {
        _emphasis.set(kind == EmphasisKind::PREEMPH, CORNER_HZ);
        _low.set(false, CUT_ABOVE_HZ);
    }

    EmphasisKind getKind() const { return _kind; }

    void reset() override {
        _emphasis.reset();
        _low.reset();
        _limiter.reset();
    }

    void process(int16_t* pcm48k, unsigned blockSize) override {
        double d[960];
        float f[960];
        for (unsigned at = 0; at < blockSize; at += 960) {
            const unsigned n = std::min(blockSize - at, 960u);
            std::copy(pcm48k + at, pcm48k + at + n, d);
            _emphasis.process(d, n);
            if (_kind == EmphasisKind::PREEMPH)
                _low.process(d, n);
            std::copy(d, d + n, f);
            float* ch[1] = { f };
            _limiter.process(ch, n);
            for (unsigned i = 0; i < n; i++)
                pcm48k[at + i] = (int16_t)std::lround(f[i]);
        }
    }

private:
    const EmphasisKind _kind;
    dsp::Emphasis _emphasis;
    dsp::SteepFilter _low;
    BrickWallLimiter _limiter;
};

    }
}
