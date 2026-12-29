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
 * Something that wants what each call sends us, by itself: after the decoding (and the 
 * concealment of what was lost), before anything that mutes or changes it, and before the mix.
 * It is called in the audio thread, so it has to be quick and must not block.
 */
class CallAudio {
public:

    virtual ~CallAudio() { }

    /**
     * @param call Which call (it can be another node's later on)
     * @param node The node number, or call sign, of the far end
     * @param pcm BLOCK_SIZE_48K samples. Nothing comes when it isn't transmitting.
     */
    virtual void callAudio(const void* call, const char* node, const int16_t* pcm) = 0;
};

    }
}
