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
#include <vector>

#include "PCM16Frame.h"

namespace kc1fsz {
    namespace amp {

/**
 * Looks for the sub-audible signalling that radios put under the voice: a 
 * CTCSS ("PL") tone or a DCS ("DPL") code. A caller that is sending one 
 * of these unknowingly makes the level measurement read high, since the tone
 * is often the loudest thing in the recording.
 *
 * This runs once on a finished recording, not on live audio.
 */
class SubAudibleDetector {
public:

    struct CtcssResult {
        bool found = false;
        // The standard tone that it is (ex: 100.0)
        float toneHz = 0;
        // What was actually measured
        float measuredHz = 0;
        // Level of the tone, dBFS (peak of the sine)
        float levelDb = -96;
    };

    struct DcsResult {
        bool found = false;
        // The 3-digit octal code as a number (ex: 023 is 0x13)
        unsigned code = 0;
        // True if the code only matches with the bits inverted (the polarity of 
        // the audio path can be reversed)
        bool inverted = false;
        // Level of the data signal, dBFS
        float levelDb = -96;
    };

    static constexpr unsigned CTCSS_TONE_COUNT = 50;
    static const float CTCSS_TONES[CTCSS_TONE_COUNT];
    static constexpr unsigned DCS_CODE_COUNT = 83;
    static const uint16_t DCS_CODES[DCS_CODE_COUNT];

    /**
     * The 23-bit Golay word that is sent for a DCS code. The first bit on the air
     * is bit 0: the 9 code bits (LSB first), 1 0 0 read as 0 0 1, and 11 check bits.
     */
    static uint32_t dcsWord(unsigned code);

    /**
     * Makes the 1 kHz signal that the detectors work on from 48 kHz frames.
     * @param startFrame First frame, @param endFrame One past the last.
     * @returns Samples scaled so that 1.0 is full scale.
     */
    static std::vector<float> decimate(const std::vector<PCM16Frame>& audio48k, 
        unsigned startFrame, unsigned endFrame);

    /**
     * @param x1k From decimate().
     */
    static CtcssResult detectCtcss(const std::vector<float>& x1k);
    static DcsResult detectDcs(const std::vector<float>& x1k);

    /**
     * Looks for both. A radio sends one or the other, and the data of a DCS code 
     * repeats every 23 bits, which makes lines in the spectrum that look like a 
     * (weaker) tone, so a tone that is well below a DCS signal is ignored.
     */
    static void detect(const std::vector<float>& x1k, CtcssResult& ctcss, DcsResult& dcs);
};

    }
}
