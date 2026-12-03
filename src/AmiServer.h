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

#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "NodeCommands.h"
#include "StatsCounters.h"

namespace kc1fsz {

class Log;

    namespace amp {

/**
 * The part of the Asterisk Manager Interface (AMI) that dashboards for
 * AllStarLink nodes use (allmon3), answered the way ASL3's Asterisk does:
 *
 *   Login (Username/Secret), Logoff, Ping
 *   Command          Runs a NodeCommands command (rpt stats, rpt cmd ... ilink,
 *                    core show uptime ...). Replies with Output: lines.
 *   RptStatus        Command: XStat (the connections, linked nodes, RPT_*
 *                    variables) or SawStat (keyed, seconds since key/unkey).
 *
 * No events are sent. Users come from a JSON file:
 *
 *   {"users": [{"username": "allmon", "secret": "...", "write": true,
 *               "permit": ["127.0.0.1", "192.168.1.0/24"]}]}
 *
 * A user without "permit" may connect from anywhere; "write": false means
 * the commands that change something are refused.
 */
class AmiServer {
public:

    struct User {
        std::string name;
        std::string secret;
        bool write = true;
        // IPv4 networks (address, mask), or exact IPv6 addresses (as text)
        std::vector<std::pair<uint32_t, uint32_t>> permit4;
        std::vector<std::string> permit6;
        bool anywhere = true;
    };

    AmiServer(Log& log, const NodeCommands& commands, const StatsCounters& counters,
        const std::string& nodeNumber);
    ~AmiServer();

    bool loadUsers(const std::string& path, std::string& err);
    /** For tests. */
    void addUser(const User& u) { _users.push_back(u); }

    /**
     * @param bind host:port, ex: 127.0.0.1:5038, 0.0.0.0:5038, [::]:5038
     */
    bool start(const std::string& bind, std::string& err);
    void stop();

    // ----- The protocol, without the network (also for tests)

    struct Session {
        std::string peerIp;
        bool loggedIn = false;
        User user;
        bool close = false;
    };

    /** The greeting sent when a client connects. */
    static const char* BANNER;

    /**
     * Answers one message (the headers of one action). Keys are matched
     * without regard to case or surrounding spaces.
     */
    std::string handle(Session& s, const std::map<std::string, std::string>& headers);

    /** Splits a message ("Key: value" lines) into headers (keys in lower case). */
    static std::map<std::string, std::string> parse(const std::string& message);

    static bool permitted(const User& u, const std::string& ip);
    static bool parsePermit(const std::string& p, User& u, std::string& err);

private:

    void _acceptLoop();
    void _serve(int fd, std::string peerIp);
    std::string _node() const;

    Log& _log;
    const NodeCommands& _commands;
    const StatsCounters& _counters;
    const std::string _nodeNumber;
    std::vector<User> _users;

    int _listenFd = -1;
    std::atomic<bool> _running { false };
    std::thread _thread;
    std::mutex _connMutex;
    std::vector<int> _connFds;
    struct Conn {
        std::thread thread;
        std::shared_ptr<std::atomic<bool>> done;
    };
    std::vector<Conn> _conns;
};

    }
}
