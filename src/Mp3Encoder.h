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
#include <string>
#include <vector>
#include <memory>

#include "amp/Resampler.h"

// Opaque handle from libmp3lame
struct lame_global_struct;

namespace kc1fsz {
    namespace amp {

/**
 * Turns 20ms blocks of 48 kHz audio (mono, or interleaved stereo) into MP3
 * (CBR), resampling to 16 kHz or 8 kHz first if that's what's wanted.
 *
 * At 8 kHz this makes MPEG-2.5 layer 3, e.g. 16 kbps mono for Broadcastify.
 */
class Mp3Encoder {
public:

    // Nothing leaves the encoder above this (-0.1 dBFS)
    static constexpr int16_t CEILING = 32392;

    Mp3Encoder();
    ~Mp3Encoder();
    Mp3Encoder(const Mp3Encoder&) = delete;
    Mp3Encoder& operator=(const Mp3Encoder&) = delete;

    /**
     * @param sampleRate 48000, 16000 or 8000.
     * @param channels 1 or 2.
     * @param bitrateKbps LAME rounds this to the nearest rate that the MPEG
     *   version at the chosen sampling rate allows.
     * @returns False (with err set) if the settings aren't usable.
     */
    bool init(unsigned sampleRate, unsigned channels, unsigned bitrateKbps, 
        std::string& err);

    /** Starts a fresh stream (so that it starts on a clean frame boundary). */
    bool restart();

    /**
     * @param pcm48k One 20ms block: 960 samples (mono) or 1920 (stereo, 
     *   interleaved).
     * @param out MP3 bytes are appended here, which may be nothing at all 
     *   since the encoder works in larger frames than 20ms.
     */
    void encode(const int16_t* pcm48k, std::vector<uint8_t>& out);

    unsigned getSampleRate() const { return _sampleRate; }
    unsigned getChannels() const { return _channels; }
    /** The rate that LAME actually used, in kbps. */
    unsigned getActualBitrateKbps() const { return _actualKbps; }

private:

    void _close();

    unsigned _sampleRate = 0, _channels = 0, _kbps = 0, _actualKbps = 0;
    lame_global_struct* _lame = nullptr;
    // One per channel
    Resampler _resamplers[2];
};

    }
}
