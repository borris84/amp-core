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

#include <mutex>
#include <set>

namespace kc1fsz {
    namespace amp {

/**
 * The calls that have ended, so that the speech they asked for and that hasn't
 * been made yet isn't made (with nobody to hear it, and the next caller 
 * waiting behind it). Keyed by the call id that a request comes from, which 
 * isn't used again (see BridgeCall's session id). Safe from any thread.
 */
class TTSCancel {
public:

    static void cancel(unsigned callId) {
        std::lock_guard<std::mutex> lock(_mutex());
        std::set<unsigned>& s = _set();
        s.insert(callId);
        // The oldest go (the ids only go up)
        while (s.size() > 1000)
            s.erase(s.begin());
    }

    static bool isCancelled(unsigned callId) {
        std::lock_guard<std::mutex> lock(_mutex());
        return _set().count(callId) != 0;
    }

private:

    static std::mutex& _mutex() { static std::mutex m; return m; }
    static std::set<unsigned>& _set() { static std::set<unsigned> s; return s; }
};

    }
}
