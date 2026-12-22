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
 * One call's audio for one 20ms tick (48 kHz mono, BLOCK_SIZE_48K samples).
 * The two blocks are added together, either can be null when the call 
 * had nothing at that point.
 */
struct BridgeTapSource {
    // Stable for the life of the call (the Bridge uses the call slot).
    unsigned id;
    const int16_t* a;
    const int16_t* b;
    // The node (for fixed stereo positions), or null (ex: playback)
    const char* name = nullptr;
    // The sampling rate of the call's CODEC (what it really carries: 8000 for 
    // ulaw), 48000 for playback
    unsigned rate = 48000;
    // The call is keyed (it says it is transmitting)
    bool keyed = false;
};

/**
 * Something that wants a copy of the Bridge's audio (i.e. streaming). The 
 * Bridge calls this once every audio tick, in the audio thread, so it 
 * needs to be fast and must not block.
 */
class BridgeTap {
public:

    virtual ~BridgeTap() { }

    /**
     * @param sources One entry for each call that is taking part, whether or
     * not it has audio this tick (so that connection order can be tracked). 
     * Valid only for the duration of the call.
     */
    virtual void tapAudio(const BridgeTapSource* sources, unsigned count) = 0;
};

    }
}
