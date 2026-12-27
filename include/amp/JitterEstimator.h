/**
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
#include <cstdint>

namespace kc1fsz {
    namespace amp {

/**
 * Learns how much delay the audio of one call needs. How long a frame took to get here
 * (with an unknown offset between the two clocks) is compared with the fastest of the last
 * 2 seconds of frames: how much later it was is its lateness. The delay is what covers 99% 
 * of them, with the older ones counting less and less (half after about 28 s of audio).
 */
class JitterEstimator {
public:

    void setLimits(unsigned minMs, unsigned maxMs) {
        _minMs = minMs;
        _maxMs = std::max(minMs, maxMs);
    }

    void reset() {
        _count = _next = 0;
        _seen = 0;
        _total = 0;
        std::fill(_bins, _bins + BINS, 0.0f);
    }

    /** Called with each frame that arrives. */
    void add(uint32_t rxMs, uint32_t origMs) {
        if (_seen == 0)
            _ref = rxMs - origMs;
        const int32_t flight = _flight(rxMs, origMs);
        if (_count) {
            const int32_t gapMs = (int32_t)(rxMs - _lastRxMs);
            const int32_t late = flight - baseMs();
            // The clocks of the two ends have moved apart in a long pause
            if (gapMs > IDLE_MS)
                _count = _next = 0;
            // Nothing came for a while, and now this, much later than expected: the network 
            // stood still, or the other end has started its timestamps again. Compared with
            // the frames from here on in both cases.
            else if (gapMs > GAP_MS && late > (int32_t)targetMs()) {
                // (the frames that are right behind it were late too)
                if (gapMs <= STALL_MAX_MS)
                    for (int32_t l = std::min(late, gapMs); l > 0; l -= TICK_MS)
                        _learn(l);
                _count = _next = 0;
            }
        }
        _lastRxMs = rxMs;
        _window[_next] = flight;
        _next = (_next + 1) % WINDOW;
        _count = std::min(_count + 1, WINDOW);
        _learn(flight - baseMs());
        _seen++;
    }

    /** @returns The delay after the fastest frames that a transmission should have. */
    unsigned targetMs() const {
        unsigned ms = 0;
        // The upper edge of the bin where all but 1% has been counted
        float left = _total;
        for (unsigned i = 0; i < BINS; i++) {
            left -= _bins[i];
            if (left <= _total * 0.01f) {
                ms = (i + 1) * BIN_MS + GUARD_MS;
                break;
            }
        }
        // Not much is known yet
        if (_seen < LEARN_FRAMES)
            ms = std::max(ms, START_MS);
        return std::clamp(ms, _minMs, _maxMs);
    }

    /** 
     * @returns How much longer a frame has to wait at localMs to be played with the delay
     * of delayMs after the fastest ones. Negative if it is later than that already.
     */
    int32_t waitMs(uint32_t localMs, uint32_t origMs, unsigned delayMs) const {
        return baseMs() + (int32_t)delayMs - _flight(localMs, origMs);
    }

    unsigned maxMs() const { return _maxMs; }

private:

    static constexpr int32_t TICK_MS = 20;
    static constexpr unsigned WINDOW = 100;
    static constexpr unsigned BINS = 50, BIN_MS = 10;
    // For the 20 ms tick, which isn't exact
    static constexpr unsigned GUARD_MS = 10;
    static constexpr unsigned START_MS = 100, LEARN_FRAMES = 100;
    static constexpr int32_t GAP_MS = 60, STALL_MAX_MS = 1000, IDLE_MS = 10000;
    static constexpr float KEEP = 0.9995f;

    int32_t _flight(uint32_t rxMs, uint32_t origMs) const {
        return (int32_t)(rxMs - origMs - _ref);
    }

    int32_t baseMs() const {
        return _count ? *std::min_element(_window, _window + _count) : 0;
    }

    void _learn(int32_t lateMs) {
        for (float& b : _bins)
            b *= KEEP;
        _total = _total * KEEP + 1.0f;
        _bins[std::min((unsigned)std::max(lateMs, (int32_t)0) / BIN_MS, BINS - 1)] += 1.0f;
    }

    unsigned _minMs = 40, _maxMs = 200;
    uint32_t _ref = 0, _lastRxMs = 0;
    int32_t _window[WINDOW] = { 0 };
    unsigned _count = 0, _next = 0;
    unsigned _seen = 0;
    float _bins[BINS] = { 0 };
    float _total = 0;
};

    }
}
