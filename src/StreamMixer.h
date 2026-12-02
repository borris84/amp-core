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

#include <cstdint>
#include <vector>
#include <functional>

#include "amp/Ampersand.h"
#include "BridgeTap.h"
#include "BrickWallLimiter.h"

namespace kc1fsz {
    namespace amp {

/**
 * Mixes the calls handed over by the Bridge into the master stream audio:
 * a mono bus and/or a stereo bus, both 48 kHz, each through a brick wall 
 * limiter at -0.1 dBFS. The buses are only built if something is listening 
 * to them.
 *
 * Stereo placement: each call gets a position when it connects and keeps it
 * until it ends (the lowest free position is used):
 *
 *   1st call   centre (channels 1 and 2)
 *   2nd call   100% left
 *   3rd call   100% right
 *   4th call   50% left
 *   5th call   50% right
 *   6th call   33% left
 *   7th call   33% right
 *   ...
 *
 * so the more calls there are, the closer to the centre they sit. The pan
 * is constant-power: the centre is -3 dB in each channel and a full left or 
 * right is on one channel only. "50% left" is half way from the centre to 
 * the left. The mono bus is a plain sum.
 */
class StreamMixer : public BridgeTap {
public:

    static constexpr unsigned BLOCK = BLOCK_SIZE_48K;

    /**
     * Receives 20ms of limited 48 kHz audio. Called in the audio thread, 
     * so it needs to be fast. Stereo is interleaved L, R.
     */
    using Sink = std::function<void(const int16_t* pcm, unsigned frames)>;

    StreamMixer();

    void addMonoSink(Sink sink) { _monoSinks.push_back(sink); }
    void addStereoSink(Sink sink) { _stereoSinks.push_back(sink); }

    /**
     * The left/right gains for a position (0 is the first connection).
     * Public for testing.
     */
    static void panGains(unsigned slot, float& left, float& right);

    // ----- BridgeTap --------------------------------------------------------

    virtual void tapAudio(const BridgeTapSource* sources, unsigned count);

    /**
     * @returns The most gain reduction (as a linear gain) applied by 
     * either limiter since the last call, mostly for testing/diagnostics.
     */
    float takeMinLimiterGain();

private:

    static constexpr unsigned NO_OWNER = 0xffffffff;

    unsigned _slotFor(unsigned id);

    std::vector<Sink> _monoSinks;
    std::vector<Sink> _stereoSinks;
    BrickWallLimiter _monoLimiter;
    BrickWallLimiter _stereoLimiter;
    // The id of the call that holds each position
    std::vector<unsigned> _slotOwner;
    float _minGain = 1.0f;
};

    }
}
