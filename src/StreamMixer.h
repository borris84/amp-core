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
#include <functional>
#include <atomic>
#include <map>
#include <mutex>
#include <string>
#include <vector>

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

    /** Where a position in the order is, from -1 (left) to +1 (right). */
    static float slotPosition(unsigned slot);

    /** The left/right gains for a position from -1 (left) to +1 (right). */
    static void gainsFor(float pos, float& left, float& right);

    /**
     * Fixed stereo positions for some nodes, from -1 (hard left) to +1 (hard
     * right). These nodes are always placed there. The others take the next 
     * free position in the usual order, skipping any position that a node 
     * with a fixed one is using (a node that has one of those positions when 
     * the fixed node connects is moved to the next free one). Thread-safe:
     * they can change while the audio runs (from the next 20 ms on: a node
     * whose fixed position goes takes the next free position).
     */
    void setPositions(const std::map<std::string, float>& positions) {
        std::lock_guard<std::mutex> g(_posMutex);
        _pendingFixed = positions;
        _posChanged = true;
    }
    std::map<std::string, float> getPositions() const {
        std::lock_guard<std::mutex> g(_posMutex);
        return _pendingFixed;
    }

    /**
     * Parses "506310:-100,506311:100,506315:0" (percent, -100 left to 100 
     * right; "=" works too) into positions from -1 to +1.
     * @param errors The entries that were left out, and why.
     */
    static std::map<std::string, float> parsePositions(const std::string& text, 
        std::vector<std::string>& errors);

    // ----- BridgeTap --------------------------------------------------------

    virtual void tapAudio(const BridgeTapSource* sources, unsigned count);

    /**
     * @returns The most gain reduction (as a linear gain) applied by 
     * either limiter since the last call, mostly for testing/diagnostics.
     */
    float takeMinLimiterGain();

private:

    static constexpr unsigned NO_OWNER = 0xffffffff;

    unsigned _slotFor(unsigned id, const std::vector<float>& blocked);

    std::vector<Sink> _monoSinks;
    std::vector<Sink> _stereoSinks;
    BrickWallLimiter _monoLimiter;
    BrickWallLimiter _stereoLimiter;
    // The id of the call that holds each position
    std::vector<unsigned> _slotOwner;
    // (the audio's own copy, and what other threads give it)
    std::map<std::string, float> _fixed;
    mutable std::mutex _posMutex;
    std::map<std::string, float> _pendingFixed;
    std::atomic<bool> _posChanged { false };
    float _minGain = 1.0f;
};

    }
}
