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

#include "AudioFilter.h"

namespace kc1fsz {
    namespace amp {

/**
 * Takes the noise out of speech, with RNNoise. It is made for voices: steady tones 
 * get through as well, but music and data may not. The audio comes out 10 ms later. 
 */
class NoiseReducer : public AudioFilter {
public:
    NoiseReducer();
    ~NoiseReducer();
    NoiseReducer(const NoiseReducer&) = delete;
    NoiseReducer& operator=(const NoiseReducer&) = delete;

    void reset() override;
    void process(int16_t* pcm48k, unsigned blockSize) override;
    void process(float* x, unsigned blockSize) override;

private:
    // (RNNoise's DenoiseState)
    void* _state;
};

    }
}
