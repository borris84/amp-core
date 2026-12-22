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

#include <string>
#include <vector>

#include "NodeCommands.h"
#include "StatsCounters.h"

namespace kc1fsz {
    namespace amp {

/**
 * The nodes of a program that runs several (amp-hub can run several nodes on
 * one port), for the control socket and AMI: a command goes to the node it
 * names, the way app_rpt does it:
 *
 *   rpt stats 506317, rpt cmd 506317 ilink 3 2000, rpt playback 506317 ...
 *   node 506311 calls        (any command, for the node given)
 *   rpt localnodes           (the nodes here)
 *
 * Anything else goes to the first node. Thread-safe (the commands are).
 */
class NodeDirectory {
public:

    struct Entry {
        // Empty: the node number that the counters have (amp-server's, which the
        // configuration sets and can change)
        std::string number;
        const NodeCommands* commands = nullptr;
        const StatsCounters* counters = nullptr;
    };

    void add(const std::string& number, const NodeCommands* commands, const StatsCounters* counters) {
        Entry e;
        e.number = number;
        e.commands = commands;
        e.counters = counters;
        _entries.push_back(e);
    }

    const std::vector<Entry>& entries() const { return _entries; }
    /** An entry's node number now (see Entry::number). */
    static std::string numberOf(const Entry& e) {
        return (e.number.empty() && e.counters) ? e.counters->getNodeNumber() : e.number;
    }
    const Entry* find(const std::string& number) const;

    /** From the control socket (the socket's permissions apply). */
    std::string execute(const std::string& line) const { return _route(line, false, false); }

    /** From AMI (the user's permission applies). */
    std::string execute(const std::string& line, bool canChange) const { return _route(line, true, canChange); }

    /** The node that a command is for ("" for the first one). Public for tests. */
    static std::string nodeOf(const std::vector<std::string>& words);

private:

    std::string _route(const std::string& line, bool perUser, bool canChange) const;

    std::vector<Entry> _entries;
};

    }
}
