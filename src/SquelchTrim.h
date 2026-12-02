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

#include <map>
#include <mutex>
#include <string>

namespace kc1fsz {
    namespace amp {

/**
 * The squelch trim of each node: how much of the end of each of its transmissions 
 * is cut off. For a node whose squelch tail is long and that can't do anything about 
 * it. The audio from that node is delayed by that much, and when it stops sending 
 * the audio that is still held is thrown away, so the transmission starts that much
 * later and ends at the same time, minus the tail.
 *
 * This is the table of the settings (by node number, or call sign for an app). It
 * is kept in a file (JSON, {"trims": {"1999": 300}}) so that it stays when the 
 * program is restarted, and can be changed while the program is running.
 * It can be used from any thread.
 */
class SquelchTrim {
public:

    // More than this isn't a trim, it's a delay
    static constexpr unsigned MAX_MS = 2000;

    /**
     * @returns The trim of a node in milliseconds, 0 if it hasn't got one. 
     */
    unsigned get(const std::string& node) const;

    /**
     * Sets (or, if ms is 0, removes) the trim of a node, and saves the table if 
     * there is a file.
     * @returns False (and err says why) if the trim isn't allowed. If it is 
     * changed but can't be saved then true is returned and err says so.
     */
    bool set(const std::string& node, unsigned ms, std::string& err);

    std::map<std::string, unsigned> all() const;

    /**
     * Reads the file, and remembers it for saving. A file that isn't there is
     * the same as an empty one.
     * @returns False (and err says why) if it can't be read; the table is empty.
     */
    bool load(const std::string& path, std::string& err);

    /** Node numbers and call signs: letters, digits, - and _ up to 15 characters. */
    static bool validNode(const std::string& node);

private:

    bool _save(std::string& err) const;

    mutable std::mutex _mutex;
    std::map<std::string, unsigned> _trims;
    std::string _path;
};

    }
}
