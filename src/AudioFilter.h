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
    /** 
     * The same for samples that may be over the int16 range. 
     * @param x In int16 units
     */
    virtual void process(float* x, unsigned blockSize) {
        int16_t pcm[960];
        for (unsigned at = 0; at < blockSize; at += 960) {
            const unsigned n = std::min(blockSize - at, 960u);
            for (unsigned i = 0; i < n; i++)
                pcm[i] = (int16_t)std::lround(std::clamp(x[at + i], -32767.0f, 32767.0f));
            process(pcm, n);
            std::copy(pcm, pcm + n, x + at);
        }
    }
};

/**
 * The audio processing of a radio (or a microphone and speaker), see AudioProcessing. 
 * All of it is called from the main thread, with blocks of 20 ms at 48K. Float samples are
 * in int16 units, but may be over the int16 range.
 */
class RadioAudio {
public:
    virtual ~RadioAudio() { }

    // ----- Received audio (what the node hears) 

    /** There is something to do: rxBefore() and rxAfter() are used */
    virtual bool isRxOn() const = 0;
    /** A transmission starts. @param gapMs The time since the last one */
    virtual void rxStart(uint32_t gapMs) = 0;
    /** De-emphasis, gain, band-pass and PL filter: before noise reduction */
    virtual void rxBefore(float* x, unsigned n) = 0;
    /** Equalizer and dynamics: after it */
    virtual void rxAfter(float* x, unsigned n) = 0;
    /** De-emphasis only, for the DTMF decoder. @returns False if there is none */
    virtual bool rxForDtmf(int16_t* pcm48k, unsigned n) = 0;

    // ----- What the radio hears from the node, without speech and tones

    virtual bool isTxOn() const = 0;
    virtual void txStart(uint32_t gapMs) = 0;
    virtual void txProcess(int16_t* pcm48k, unsigned n) = 0;

    // ----- All that the radio sends, with speech and tones: pre-emphasis

    virtual void outStart() = 0;
    virtual void outProcess(int16_t* pcm48k, unsigned n) = 0;
};

    }
}
