/**
 * Copyright (C) 2026, Ampersand project contributors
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

#include <cstddef>
#include <cstdint>
#include <vector>

namespace kc1fsz {
    namespace amp {

/**
 * Loudness of 48 kHz mono audio, the way ITU-R BS.1770-4 / EBU R 128 measure
 * it: K-weighting, 400 ms blocks every 100 ms, an absolute gate at -70 LUFS
 * and a relative one 10 LU below. Used to bring speech (Piper, ElevenLabs)
 * to the same loudness.
 */
class Loudness {
public:

    /** Integrated loudness in LUFS (-200 for silence). Audio shorter than one
        block is measured as a single block. */
    static double integrated48k(const int16_t* pcm, size_t n);

    /**
     * Brings audio to a loudness: the gain is what reaches targetLufs, or less
     * if that would put the peak over ceilingDbfs.
     * @param before, after The loudness before and after (may be null).
     * @returns The gain applied, in dB (0 for silence).
     */
    static double normalize48k(std::vector<int16_t>& pcm, double targetLufs, double ceilingDbfs,
        double* before = nullptr, double* after = nullptr);
};

    }
}
