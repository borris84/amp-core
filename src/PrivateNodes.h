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

#include <atomic>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace kc1fsz {

class Log;

    namespace amp {

/**
 * Private nodes, the way rpt.conf's [nodes] lists them: each node number with
 * the IAX URI it is reached at (iax:radio@192.0.2.5:4569/1999,NONE). The same
 * entry is used both ways:
 *  - calling it (ilink 3 1999, the links file) goes to that URI;
 *  - a call that says it is that node is let in, even when callers have to be
 *    registered with AllStarLink, if it comes from that host's address.
 *
 * Kept in a JSON file ({"nodes": {"1999": "iax:radio@host:4569/1999,NONE"}}),
 * read again when it changes. Host names are looked up on a thread of their
 * own (again every few minutes). Thread-safe.
 */
class PrivateNodes {
public:

    PrivateNodes(Log& log);
    ~PrivateNodes();

    /** A missing file is an empty table. */
    bool load(const std::string& path, std::string& err);
    bool reloadIfChanged(std::string& err);
    void start();
    void stop();

    /** The URI to call the node at. */
    bool lookup(const std::string& node, std::string& uri) const;
    bool has(const std::string& node) const;
    /** True if this address is the node's host (looked up). */
    bool fromAddress(const std::string& node, const std::string& ip) const;
    /** An address of the node's host (as it was last looked up); false if it isn't known. */
    bool address(const std::string& node, std::string& ip) const;

    bool put(const std::string& node, const std::string& uri, std::string& err);
    bool del(const std::string& node, std::string& err);
    std::map<std::string, std::string> all() const;

    /**
     * "private" (the table and the addresses), "private put <node> <uri>",
     * "private del <node>".
     */
    std::string command(const std::vector<std::string>& args, bool canChange);

    /** "radio@host/1999" or "iax:..." -> "iax:..."; false (and why) if it isn't a URI. */
    static bool normalize(const std::string& in, std::string& uri, std::string& err);

private:

    bool _loadLocked(std::string& err);
    bool _saveLocked(std::string& err);
    void _resolveAll();
    void _run();
    static std::string _stamp(const std::string& path);

    Log& _log;
    mutable std::mutex _mutex;
    std::string _path;
    std::string _fileStamp;
    std::map<std::string, std::string> _nodes;
    // node -> the addresses of its host
    std::map<std::string, std::set<std::string>> _addrs;
    std::atomic<bool> _running { false };
    std::atomic<bool> _resolveNow { false };
    std::thread _thread;
};

    }
}
