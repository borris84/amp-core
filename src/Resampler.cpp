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
#include <cstring>
#include <cmath>
#include <cassert>

#include "amp/Resampler.h"

namespace kc1fsz {
    namespace amp {

// REMEMBER: These are in reverse order but since they are symmetrical
// and an odd number this doesn't matter.

// This is a 31-tap filter taken from the ASL code
// beta=3, fc=4200
const int16_t Resampler::F1_COEFFS[] = {
    -18, -43, -60, -60, -39, 0, 47, 88, 108, 96, 49, -22, -99, -157, -174, -137, -49, 70, 184, 258, 260, 178, 26, -160, -323, -408, -376, -216, 40, 329, 562, 656, 553, 247, -207, -697, -1078, -1199, -944, -267, 790, 2099, 3464, 4657, 5472, 5761, 5472, 4657, 3464, 2099, 790, -267, -944, -1199, -1078, -697, -207, 247, 553, 656, 562, 329, 40, -216, -376, -408, -323, -160, 26, 178, 260, 258, 184, 70, -49, -137, -174, -157, -99, -22, 49, 96, 108, 88, 47, 0, -39, -60, -60, -43, -18
};
// REMEMBER: These are in reverse order but since they are symmetrical
// and an odd number this doesn't matter.
// beta=3, fc=4300
const int16_t Resampler::F2_COEFFS[] = {
    -18, -43, -60, -60, -39, 0, 47, 88, 108, 96, 49, -22, -99, -157, -174, -137, -49, 70, 184, 258, 260, 178, 26, -160, -323, -408, -376, -216, 40, 329, 562, 656, 553, 247, -207, -697, -1078, -1199, -944, -267, 790, 2099, 3464, 4657, 5472, 5761, 5472, 4657, 3464, 2099, 790, -267, -944, -1199, -1078, -697, -207, 247, 553, 656, 562, 329, 40, -216, -376, -408, -323, -160, 26, 178, 260, 258, 184, 70, -49, -137, -174, -157, -99, -22, 49, 96, 108, 88, 47, 0, -39, -60, -60, -43, -18
};

const int16_t Resampler::F16_COEFFS[] = {
// Kaiser Window, N1 = 71. beta1 = 1, cutoff_hz1 = 7700
    -154, 69, 246, 198, -47, -269, -249, 17, 292, 309, 24, -314, -380, -79, 334, 465, 151, -353, -573, -252, 369, 715, 396, -382, -918, -620, 393, 1254, 1025, -401, -1956, -2010, 406, 4678, 8771, 10456, 8771, 4678, 406, -2010, -1956, -401, 1025, 1254, 393, -620, -918, -382, 396, 715, 369, -252, -573, -353, 151, 465, 334, -79, -380, -314, 24, 309, 292, 17, -249, -269, -47, 198, 246, 69, -154
};

void Resampler::setRates(unsigned inRate, unsigned outRate) {

    _inRate = inRate;
    _outRate = outRate;

    if (_inRate == _outRate) {
        // No filter needed
        _coeffs = nullptr; _taps = 0;
    } else if (_inRate == 8000 && _outRate == 48000) {
        _coeffs = F1_COEFFS; _taps = F1_TAPS;
    } else if (_inRate == 48000 && _outRate == 8000) {
        _coeffs = F2_COEFFS; _taps = F2_TAPS;
    } else if (_inRate == 16000 && _outRate == 48000) {
        _coeffs = F16_COEFFS; _taps = F16_TAPS;
    } else if (_inRate == 48000 && _outRate == 16000) {
        _coeffs = F16_COEFFS; _taps = F16_TAPS;
    } else {
        assert(false);
    }
    // -0.1 dBFS, 2 ms ahead, back up over 100 ms
    if (_taps)
        _limiter = std::make_unique<BrickWallLimiter>(1, -0.1f, 100.0f, _outRate, _outRate / 500);
    else
        _limiter.reset();
    reset();
}

void Resampler::reset() {
    memset(_hist, 0, sizeof(_hist));
    if (_limiter)
        _limiter->reset();
}

unsigned Resampler::getInBlockSize() const {
    return _getBlockSize(_inRate);
}

unsigned Resampler::getOutBlockSize() const {
    return _getBlockSize(_outRate);
}

unsigned Resampler::_getBlockSize(unsigned rate) const {
    if (rate == 8000)
        return BLOCK_SIZE_8K;
    if (rate == 16000)
        return BLOCK_SIZE_16K;
    else if (rate == 48000)
        return BLOCK_SIZE_48K;
    else 
        assert(false);
}

void Resampler::resample(const int16_t* inBlock, unsigned inSize, 
    int16_t* outBlock, unsigned outSize) {
    assert(_inRate != 0 && _outRate != 0);
    if (_inRate == _outRate) {
        assert(inSize == outSize);
        memcpy(outBlock, inBlock, sizeof(int16_t) * getInBlockSize());
    }
    else if (_inRate == 8000 && _outRate == 48000) {
        assert(inSize == BLOCK_SIZE_8K);
        assert(outSize == BLOCK_SIZE_48K);
        // Perform the upsampling to 48k (each sample 6 times), then the LPF
        int16_t* p1 = _hist + _taps - 1;
        for (unsigned i = 0; i < BLOCK_SIZE_8K; i++)
            for (unsigned j = 0; j < 6; j++)
                *(p1++) = inBlock[i];
        _filter(BLOCK_SIZE_48K, 1, outBlock);
    }
    // NOTE: This is a particularly performance-critical area given the 
    // scenario with a lot of 8K callers attached to a conference bridge
    // which natively runs at 48K.
    else if (_inRate == 48000 && _outRate == 8000) {
        assert(inSize == BLOCK_SIZE_48K);
        assert(outSize == BLOCK_SIZE_8K);
        // The LPF, then every 6th sample (decimating)
        memcpy(_hist + _taps - 1, inBlock, BLOCK_SIZE_48K * sizeof(int16_t));
        _filter(BLOCK_SIZE_8K, 6, outBlock);
    }
    else if (_inRate == 16000 && _outRate == 48000) {
        assert(inSize == BLOCK_SIZE_16K);
        assert(outSize == BLOCK_SIZE_48K);
        int16_t* p1 = _hist + _taps - 1;
        for (unsigned i = 0; i < BLOCK_SIZE_16K; i++)
            for (unsigned j = 0; j < 3; j++)
                *(p1++) = inBlock[i];
        _filter(BLOCK_SIZE_48K, 1, outBlock);
    }
    else if (_inRate == 48000 && _outRate == 16000) {
        assert(inSize == BLOCK_SIZE_48K);
        assert(outSize == BLOCK_SIZE_16K);
        memcpy(_hist + _taps - 1, inBlock, BLOCK_SIZE_48K * sizeof(int16_t));
        _filter(BLOCK_SIZE_16K, 3, outBlock);
    }
    else {
        assert(false);
    }
}

void Resampler::_filter(unsigned outSize, unsigned step, int16_t* outBlock) {
    // The same arithmetic as CMSIS-DSP's q15 FIR (a 32-bit sum of the products,
    // shifted down 15), but kept in 32 bits: no wrapping around. (The sum fits:
    // the coefficients' magnitudes add up to under 2^16.) The coefficients are 
    // symmetrical, so half of the multiplies are saved.
    const unsigned half = _taps >> 1;
    const int16_t* h = _hist;
    for (unsigned k = 0; k < outSize; k++, h += step) {
        int32_t a = 0;
        for (unsigned i = 0; i < half; i++)
            a += ((int32_t)h[i] + (int32_t)h[_taps - 1 - i]) * _coeffs[i];
        a += (int32_t)h[half] * _coeffs[half];
        _acc[k] = (float)(a >> 15);
    }
    // Keep the last _taps - 1 samples for the next block
    memmove(_hist, _hist + BLOCK_SIZE_48K, (_taps - 1) * sizeof(int16_t));
    // What would go over full scale is turned down
    float* ch[1] = { _acc };
    _limiter->process(ch, outSize);
    for (unsigned k = 0; k < outSize; k++)
        outBlock[k] = (int16_t)(_acc[k] >= 0 ? (int32_t)(_acc[k] + 0.5f) : (int32_t)(_acc[k] - 0.5f));
}

    }
}
