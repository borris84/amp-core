/**
 * Copyright (C) 2025, Bruce MacKinnon KC1FSZ, All Rights Reserved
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
#include <algorithm>
#include <memory>

// NOTE: This may be the real ARM library or a mock, depending on the
// platfom that we are building for.
#include <arm_math.h>

#include "amp/Ampersand.h"
#include "../../src/BrickWallLimiter.h"

namespace kc1fsz {
    namespace amp {

/**
 * Used to convert between various PCM16 sampling rates. The 
 * most efficient/effective method will be chosen for each
 * combination.
 *
 * The filters can go over full scale (they ring on audio that is at full scale,
 * or that has peaks between its samples that are): what would go over is turned
 * down smoothly by a look-ahead limiter at -0.1 dBFS, instead of clipping (or
 * worse, wrapping around, as CMSIS-DSP's q15 FIR does without saturation). The
 * output is 2 ms later than the input because of the limiter; audio under the
 * ceiling comes out exactly as the filter makes it.
 * 
 * NOTE: You shouldn't share resamplers between audio streams
 * since there is state maintained inside of the filter that improves
 * the quality of the transitions between each block.
 */
class Resampler {
public:

    /** 
     * Resets internal state without changing the sample rates.
     */
    void reset();

    void setRates(unsigned inRate, unsigned outRate);

    /**
     * Resamples a 20ms block of audio. The sizes of these
     * blocks is implicit in the sample rate selected, so 
     * use caution to make sure that the blocks are the 
     * correct length.
     */
    void resample(const int16_t* inBlock, unsigned inSize, int16_t* outBlock, unsigned outSize);

    unsigned getInBlockSize() const;
    unsigned getOutBlockSize() const;

public:

    // Filter 1 is the LPF used for up-sampling from 8K to 
    // 48K. This runs at 48K.
    // The original size from the ASL code:
    //static const unsigned F1_TAPS = 31;
    // Updated size
    static const unsigned F1_TAPS = 91;
    // REMEMBER: These are in reverse order but since they are symmetrical
    // and an odd number this doesn't matter.
    static const int16_t F1_COEFFS[F1_TAPS];

    // Filter 2 is the LPF used for down-sampling from 48K
    // to 8K. This runs at 48K.
    // The original size from the ASL code:
    //static const unsigned F2_TAPS = 31;
    // Updated size
    static const unsigned F2_TAPS = 91;
    // REMEMBER: These are in reverse order but since they are symmetrical
    // and an odd number this doesn't matter.
    static const int16_t F2_COEFFS[F2_TAPS];

    // LPF used for down-sampling from 48K to 16K
    static const unsigned F16_TAPS = 71;
    // REMEMBER: These are in reverse order but since they are symmetrical
    // and an odd number this doesn't matter.
    static const int16_t F16_COEFFS[F16_TAPS];

private:

    unsigned _getBlockSize(unsigned rate) const;
    // Filters the 48K block that is in _hist after the history (every
    // step-th output) into _acc, then limits it into outBlock
    void _filter(unsigned outSize, unsigned step, int16_t* outBlock);

    unsigned _inRate = 0, _outRate = 0;

    const int16_t* _coeffs = nullptr;
    unsigned _taps = 0;
    // Space for the largest possible filter: the last _taps - 1 samples (at 48K)
    // and then the new block
    static constexpr unsigned MAX_TAPS = std::max(F1_TAPS, std::max(F2_TAPS, F16_TAPS));
    int16_t _hist[MAX_TAPS + BLOCK_SIZE_48K - 1];
    float _acc[BLOCK_SIZE_48K];
    // At the output rate (made by setRates())
    std::unique_ptr<BrickWallLimiter> _limiter;
};
    }
}
