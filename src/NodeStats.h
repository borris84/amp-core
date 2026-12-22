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

#include <ctime>
#include <string>

namespace kc1fsz {

class Log;

/**
 * What a node reports to the AllStarLink stats server, as its API gives it
 * (https://stats.allstarlink.org/api/stats/<node>): the version of the
 * software that it runs ("3.10.9" for ASL3, "hamvoip-1.7.1-01/22/2022"...).
 */
class NodeStats {
public:

    // A node that hasn't reported in this long isn't reporting (nodes report
    // every minute or few)
    static constexpr unsigned DEFAULT_MAX_AGE_SEC = 15 * 60;

    struct Info {
        // The node is reporting (recently) and says what it runs
        bool reporting = false;
        std::string version;
        // How long ago it last reported (-1: not known)
        long ageSec = -1;
        // Why it isn't reporting, for the log
        std::string why;
    };

    /** What a reply of the API says (now: the time it is). */
    static Info parse(const std::string& body, time_t now,
        unsigned maxAgeSec = DEFAULT_MAX_AGE_SEC);

    /**
     * Asks the API (apiUrl + the node number) and waits for the answer, at most
     * timeoutMs.
     */
    static Info fetch(Log& log, const std::string& apiUrl, const std::string& node,
        unsigned timeoutMs, unsigned maxAgeSec = DEFAULT_MAX_AGE_SEC);
};

}
