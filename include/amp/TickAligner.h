/**
 * Copyright (C) 2025, Bruce MacKinnon KC1FSZ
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
 * Lines up the audio tick with the sound card. The tick is every 20 ms of the system clock, 
 * and the sound card finishes a block of audio every 20 ms of its own, at any point between
 * two ticks: the block then waits up to 20 ms. This works out how much later the ticks 
 * need to be, so that each one comes right after a block.
 *
 * The two clocks are never quite the same, so it follows them, slowly. When they have moved a
 * whole tick apart there is one tick more, or one less (as there was before).
 */
class TickAligner {
public:

    static constexpr int32_t TICK_US = 20000;
    // The tick is this long after the latest block (of those that are as they should be)
    static constexpr int32_t GUARD_US = 500;

    /** 
     * @param doneUs When a block of captured audio was complete 
     * @param idle Nobody would hear it now if there is a tick more or less
     */
    void add(uint64_t doneUs, bool idle) {
        _at[_next] = (int32_t)(doneUs % TICK_US);
        _next = (_next + 1) % WINDOW;
        _count = std::min(_count + 1, WINDOW);
        if (_count < FIRST)
            return;
        // Where they are, from where the tick is now (the newest one, before that is known)
        const int32_t ref = _locked ? _phaseUs : (int32_t)(doneUs % TICK_US);
        int32_t d[WINDOW];
        for (unsigned i = 0; i < _count; i++)
            d[i] = _wrap(_at[i] - ref);
        std::sort(d, d + _count);
        const int32_t median = d[_count / 2];
        // A block that is very late is because the program was busy, and so is its tick
        int32_t latest = median;
        for (unsigned i = _count / 2; i < _count && d[i] <= median + BUSY_US; i++)
            latest = d[i];
        _spreadUs = latest - median;
        const int32_t move = latest + GUARD_US;
        if (!_locked || median < -FAR_US || median > FAR_US) {
            // The first time, or the sound card was opened again
            _phaseUs = (((ref + move) % TICK_US) + TICK_US) % TICK_US;
            _locked = true;
        } 
        else {
            _phaseUs += std::clamp(move, -SLEW_US, SLEW_US);
            // (not at 0 and 20 ms, so that it doesn't go back and forth, and later while
            // there is audio: it can take minutes until it has to be)
            const int32_t limit = idle ? WRAP_US : WRAP_BUSY_US;
            if (_phaseUs >= TICK_US + limit)
                _phaseUs -= TICK_US;
            else if (_phaseUs < -limit)
                _phaseUs += TICK_US;
        }
    }

    /** @returns How much later the ticks should be */
    int32_t getPhaseUs() const { return _phaseUs; }
    bool isLocked() const { return _locked; }
    /** @returns How much later than usual the blocks are at worst */
    int32_t getSpreadUs() const { return _spreadUs; }

private:

    static constexpr unsigned WINDOW = 100, FIRST = 25;
    static constexpr int32_t BUSY_US = 4000, FAR_US = 6000, SLEW_US = 20, WRAP_US = 2000, WRAP_BUSY_US = 15000;

    /** @returns The same place in the tick, from -10 to 10 ms */
    static int32_t _wrap(int32_t us) {
        us %= TICK_US;
        if (us >= TICK_US / 2) us -= TICK_US;
        else if (us < -TICK_US / 2) us += TICK_US;
        return us;
    }

    int32_t _at[WINDOW] = {};
    unsigned _next = 0, _count = 0;
    bool _locked = false;
    int32_t _phaseUs = 0;
    int32_t _spreadUs = 0;
};

    }
}
