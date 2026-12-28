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
#include <functional>
#include <utility>
#include <vector>
#include <ctime>
#include <string>
#include <thread>

#include "NodeCommands.h"
#include "NodeLists.h"
#include "StatsCounters.h"

namespace kc1fsz {

class Log;

    namespace amp {

/**
 * Keeps a connection from the node to a central management server
 * (amp-central), so that the node can be watched and run from there without
 * opening any port on the node. The node dials out (a WebSocket, normally
 * over TLS) and dials again whenever the connection drops.
 *
 * The node identifies itself with its number and a token (made on the
 * server for it): "Authorization: Bearer <token>", "X-Amp-Node: <node>".
 *
 * Messages are JSON text:
 *   node -> server  {"type": "hello", "node", "version", "uptime", ...}
 *                   {"type": "status", ...}  (when anything changes, at most
 *                     every 100 ms: who is connected, keyed, channels, ...)
 *                   {"type": "result", "id", "text"}
 *                   {"type": "ping"}  (every 15 s)
 *   server -> node  {"type": "cmd", "id", "line"}  (any amp-hub-rx command)
 *                   {"type": "fetch", "id", "file", "offset", "len"}  (part of an
 *                     archive file, len up to 256 KB)
 *                   {"type": "pong"}
 *   node -> server  (binary) for a fetch: a JSON line {"id", "offset", "size",
 *                     "eof"} or {"id", "error"}, "\n", and the bytes
 *
 * A connection that is silent for 45 s is dropped and dialed again.
 */
class CentralLink {
public:

    CentralLink(Log& log, const NodeCommands& commands, const StatsCounters& counters,
        const std::string& nodeNumber, const std::string& version);
    ~CentralLink();

    /**
     * @param url ex: wss://central.example.com/hub
     * @param caFile A CA file to check the server's certificate with (empty:
     *   the system's).
     * @param allowChanges Whether the server may run commands that change
     *   things.
     */
    bool start(const std::string& url, const std::string& token, const std::string& caFile,
        bool allowChanges, std::string& err);
    void stop();

    bool isConnected() const { return _connected; }

    /** The node's lists: their fingerprint and policies go in the status. */
    void setLists(const NodeLists* lists) { _lists = lists; }

    /** Reads part of a file for a "fetch" (the node's archive). */
    using FileReader = std::function<bool(const std::string& name, uint64_t offset, 
        size_t len, std::string& data, uint64_t& size, std::string& err)>;
    void setFileReader(FileReader f) { _fileReader = std::move(f); }

    /** Something more in the status: key: the JSON object that f gives. */
    void addStatus(const std::string& key, std::function<std::string()> f) {
        _statusParts.push_back({ key, std::move(f) });
    }

    /** 
     * Something more in the hello, for what doesn't change while the program runs: 
     * key: the JSON. Before start().
     */
    void addHello(const std::string& key, const std::string& json) { 
        _helloParts.push_back({ key, json }); 
    }

    /** The status message (also for tests). */
    static std::string statusJson(const std::string& node, const StatsCounters::NodeStatus& st,
        time_t now);

private:

    void _run();
    bool _session();

    Log& _log;
    const NodeCommands& _commands;
    const StatsCounters& _counters;
    const std::string _nodeNumber;
    const std::string _version;
    std::string _url, _token, _caFile;
    bool _allowChanges = true;
    const time_t _startTime;
    const NodeLists* _lists = nullptr;
    FileReader _fileReader;
    std::vector<std::pair<std::string, std::function<std::string()>>> _statusParts;
    std::vector<std::pair<std::string, std::string>> _helloParts;

    std::atomic<bool> _running { false };
    std::atomic<bool> _connected { false };
    std::thread _thread;
};

    }
}
