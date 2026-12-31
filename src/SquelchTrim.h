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
#include <vector>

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

    SquelchTrim() { }
    virtual ~SquelchTrim() { }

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
     * @returns False (and err says why) if it can't be read or has something wrong in 
     * it. None of it is used then: the table is what it was (empty if this is the first time).
     */
    bool load(const std::string& path, std::string& err);

    /**
     * Reads the file again, even if it hasn't changed.
     * @returns False (and err says why) if there is no file or it's no good; the
     * trims that are in use stay.
     */
    bool reload(std::string& err);

    /**
     * Reads the file again if it has changed since it was read or written here, 
     * so that it can be edited while the program runs. A file that doesn't work is only 
     * tried once (until it changes again).
     * @returns True if it was read. If it changed but wasn't any good then false is
     * returned and err says why.
     */
    bool reloadIfChanged(std::string& err);

    std::string getPath() const;

    /** Node numbers and call signs: letters, digits, - and _ up to 15 characters. */
    static bool validNode(const std::string& node);

protected:

    /** 
     * For another table of nodes that is kept in the same way.
     * @param flags The nodes are in it or not: true or false in the file (1 or 0 here).
     */
    SquelchTrim(const char* key, bool flags) : _key(key), _flags(flags) { }

    /**
     * The same, where each node has one of these words in the file (1 here is the first one, 
     * and "off" in the file is the same as not being there).
     */
    SquelchTrim(const char* key, const std::vector<std::string>& words) : _key(key), _words(words) { }

private:

    const std::string _key = "trims";
    const bool _flags = false;
    const std::vector<std::string> _words;

    bool _save(std::string& err);
    bool _loadLocked(std::string& err);
    // When the file was last changed, to the nanosecond, and how big it was
    static std::string _stamp(const std::string& path);

    mutable std::mutex _mutex;
    std::map<std::string, unsigned> _trims;
    std::string _path;
    std::string _loadedStamp;
};

/**
 * The nodes that have noise reduction: {"denoise": {"1999": true}}. 
 */
class DenoiseNodes : public SquelchTrim {
public:
    DenoiseNodes() : SquelchTrim("denoise", true) { }
};

/**
 * The nodes whose emphasis is corrected: {"emphasis": {"1999": "deemph", "2000": "preemph"}}.
 * The values are those of EmphasisKind.
 */
class EmphasisNodes : public SquelchTrim {
public:
    EmphasisNodes() : SquelchTrim("emphasis", std::vector<std::string>{ "deemph", "preemph" }) { }
};

    }
}
