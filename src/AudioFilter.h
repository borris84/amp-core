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

namespace kc1fsz {
    namespace amp {

/**
 * Something that changes audio as it goes by (ex: noise reduction). 
 */
class AudioFilter {
public:
    virtual ~AudioFilter() { }
    /** A new transmission starts: forgets what it has heard. */
    virtual void reset() = 0;
    /** @param pcm48k 20 ms of audio at 48K, changed in place. */
    virtual void process(int16_t* pcm48k, unsigned blockSize) = 0;
};

    }
}
