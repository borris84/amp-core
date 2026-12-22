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
#include <string>
#include <vector>

namespace kc1fsz {
    namespace amp {

/**
 * The permanent links of a node (app_rpt's ilink 12, 13 and 18), kept in a
 * JSON file so that they are there again after a restart:
 *
 *   {"links": [{"node": "506317", "mode": "T", "trunk": false,
 *               "target": "iax:radio@hub.example.com:4569/506317,NONE"}]}
 *
 * mode is T (transceive) or R (monitor). target (optional) is how to reach
 * the node when it isn't to be looked up. trunk marks a link to another
 * Ampersand hub (kept for the shared channels that will use it).
 *
 * The file can be written by hand; it is read again when it changes
 * (reloadIfChanged()). A file with a mistake in it is not used and the
 * links stay as they were. Changes made here are written back at once.
 * Thread-safe.
 */
class LinksFile {
public:

    struct Link {
        std::string node;
        char mode = 'T';
        bool trunk = false;
        std::string target;
        bool operator==(const Link& o) const {
            return node == o.node && mode == o.mode && trunk == o.trunk && target == o.target;
        }
    };

    /** A missing file is fine (no links). */
    bool load(const std::string& path, std::string& err);
    bool reload(std::string& err);
    /** @returns True if the file changed and was read (err is set if it was no good). */
    bool reloadIfChanged(std::string& err);

    std::vector<Link> all() const;
    bool find(const std::string& node, Link& link) const;

    /** Adds or replaces the link to link.node. */
    bool set(const Link& link, std::string& err);
    /** @returns False if there was no such link. */
    bool remove(const std::string& node, std::string& err);

    std::string getPath() const;

    /** Node numbers, call signs. */
    static bool validNode(const std::string& node);

    /**
     * The node number in a target: "iax:user@host:port/2000,secret" -> 2000,
     * a plain number is itself.
     */
    static std::string nodeOf(const std::string& target);

    /**
     * Channel calls between hubs dial "<node>+ch<N>". Splits "506317+ch2" into
     * "506317" and 2.
     * @returns The channel, 0 if there is none (the number is left as it is),
     *   or -1 if the suffix is malformed.
     */
    static int splitTrunkChannel(std::string& number) {
        const size_t p = number.find("+ch");
        if (p == std::string::npos)
            return 0;
        const std::string n = number.substr(p + 3);
        if (n.empty() || n.size() > 2 || n.find_first_not_of("0123456789") != std::string::npos ||
            std::stoi(n) < 1)
            return -1;
        number = number.substr(0, p);
        return std::stoi(n);
    }

    /** "iax:user@host:port/2000,secret" and 3 -> "iax:user@host:port/2000+ch3,secret" */
    static std::string channelTarget(const std::string& target, unsigned channel) {
        const std::string suffix = "+ch" + std::to_string(channel);
        const size_t slash = target.rfind('/');
        if (slash == std::string::npos)
            return target + suffix;
        const size_t comma = target.find(',', slash);
        if (comma == std::string::npos)
            return target + suffix;
        return target.substr(0, comma) + suffix + target.substr(comma);
    }

private:

    bool _loadLocked(std::string& err);
    bool _save(std::string& err);
    static std::string _stamp(const std::string& path);

    mutable std::mutex _mutex;
    std::string _path;
    std::string _loadedStamp;
    std::vector<Link> _links;
};

    }
}
