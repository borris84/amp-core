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

#include <map>
#include <mutex>
#include <string>

#include "FileRefresher.h"

namespace kc1fsz {

class Log;

    namespace amp {

/**
 * AllStarLink's list of nodes ("number|call sign|description|location" lines,
 * what allmon3 uses), to know who a node belongs to. Kept in a file and
 * fetched again once a day (on a thread of its own). Thread-safe.
 */
class NodeDatabase {
public:

    struct Info {
        std::string call;
        std::string desc;
        std::string loc;
    };

    NodeDatabase(Log& log);
    ~NodeDatabase();

    /**
     * @param path Where the list is kept (read now if it is there).
     * @param url Where it is fetched from (empty: never fetched).
     */
    void start(const std::string& path, const std::string& url);
    void stop();

    bool find(const std::string& node, Info& info) const;
    /** 
     * True for a node number that is complete: it is in the list, and isn't the start of 
     * a longer one.
     */
    bool isComplete(const std::string& node) const;
    size_t size() const;

    /** Reads a list in that format (public for tests). */
    bool loadFile(const std::string& path);

private:

    Log& _log;
    mutable std::mutex _mutex;
    std::map<std::string, Info> _nodes;
    FileRefresher _refresher;
};

    }
}
