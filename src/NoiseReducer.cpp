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
#include <algorithm>
#include <cassert>
#include <cmath>
#include <new>

#include "NoiseReducer.h"

// (the functions as they are called in rnnoise-all.c)
extern "C" {
    struct DenoiseState;
    DenoiseState* amp_rnn_rnnoise_create(void* model);
    int amp_rnn_rnnoise_init(DenoiseState* st, void* model);
    void amp_rnn_rnnoise_destroy(DenoiseState* st);
    float amp_rnn_rnnoise_process_frame(DenoiseState* st, float* out, const float* in);
}

namespace kc1fsz {
    namespace amp {

// RNNoise takes 10 ms at 48K
static const unsigned FRAME = 480;

NoiseReducer::NoiseReducer() 
:   _state(amp_rnn_rnnoise_create(nullptr)) {
    if (!_state)
        throw std::bad_alloc();
}

NoiseReducer::~NoiseReducer() {
    amp_rnn_rnnoise_destroy((DenoiseState*)_state);
}

void NoiseReducer::reset() {
    // Really from the start. It is tempting to keep what it knows of the noise, but after
    // some silence that makes it useless for seconds (in one of three transmissions).
    // (rnnoise_init() doesn't free what the state has, so this is a new one.)
    DenoiseState* fresh = amp_rnn_rnnoise_create(nullptr);
    if (!fresh)
        return;
    amp_rnn_rnnoise_destroy((DenoiseState*)_state);
    _state = fresh;
}

void NoiseReducer::process(int16_t* pcm48k, unsigned blockSize) {
    assert(blockSize % FRAME == 0);
    float f[FRAME];
    for (unsigned b = 0; b < blockSize; b += FRAME) {
        for (unsigned i = 0; i < FRAME; i++)
            f[i] = pcm48k[b + i];
        amp_rnn_rnnoise_process_frame((DenoiseState*)_state, f, f);
        for (unsigned i = 0; i < FRAME; i++)
            pcm48k[b + i] = (int16_t)std::lround(std::clamp(f[i], -32767.0f, 32767.0f));
    }
}

void NoiseReducer::process(float* x, unsigned blockSize) {
    assert(blockSize % FRAME == 0);
    for (unsigned b = 0; b < blockSize; b += FRAME)
        amp_rnn_rnnoise_process_frame((DenoiseState*)_state, x + b, x + b);
}

    }
}
