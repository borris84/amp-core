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
#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace kc1fsz {

class Log;

    namespace amp {

/**
 * The EchoLink directory: logs our station in (TCP port 5200, every few
 * minutes, ONLINE or BUSY with how many are connected) and keeps the list of
 * stations that are on (call sign, node number, IP), which is how stations
 * are checked: EchoLink stations only talk to stations that are in the
 * directory at the address they come from. Runs on a thread of its own;
 * the lookups are thread-safe.
 *
 * The protocol (as SvxLink's echolib speaks it): one command per connection.
 *   login:  "l" CALL 0xAC 0xAC PASSWORD "\r" "ONLINE3.38(HH:MM)" "\r" LOCATION "\r"
 *           (or BUSY3.40, OFF-V3.40) -> "OK"
 *   list:   "s" -> "@@@\n" COUNT "\n", then per station four lines (call sign,
 *           description and status, node number, IP), then "+++"
 */
class EchoLinkDirectory {
public:

    struct Station {
        std::string call;
        // "Location [ON 12:34]" (the status is in brackets at the end)
        std::string desc;
        unsigned id = 0;
        std::string ip;
    };

    EchoLinkDirectory(Log& log);
    ~EchoLinkDirectory();

    /**
     * @param servers Tried in order until one answers.
     * @param listRefreshSec How often the station list is fetched again.
     */
    void configure(const std::string& call, const std::string& password,
        const std::string& location, const std::vector<std::string>& servers,
        int port, unsigned listRefreshSec);
    void start();
    void stop();

    /** How many stations are connected (shown in the directory, BUSY when full). */
    void setStationCount(unsigned connected, unsigned max);

    bool findById(unsigned id, Station& s) const;
    bool findByCall(const std::string& call, Station& s) const;
    /** A station with this call sign at this address. */
    bool check(const std::string& call, const std::string& ip, Station& s) const;

    /** True once a list has been fetched. */
    bool loaded() const;
    size_t size() const;
    /** "logged in to X at 12:34" and the like, for the status command. */
    std::string status() const;

    /** Reads the "s" reply (public for tests). @returns false if it isn't one. */
    bool parseList(const std::string& text);

    /** The login command (public for tests). */
    static std::string loginCommand(const std::string& call, const std::string& password,
        const std::string& state, const std::string& location, const std::string& hhmm);

private:

    void _run();
    bool _login(std::string& err);
    bool _fetch(std::string& err);
    /** Sends a command to a server and returns what it says (until it closes). */
    bool _exchange(const std::string& cmd, std::string& reply, bool untilOk, std::string& err);

    Log& _log;
    std::string _call, _password, _location;
    std::vector<std::string> _servers;
    int _port = 5200;
    unsigned _listRefreshSec = 600;

    std::atomic<unsigned> _connected { 0 };
    std::atomic<unsigned> _max { 0 };
    std::atomic<bool> _countChanged { false };

    mutable std::mutex _mutex;
    std::map<unsigned, Station> _byId;
    std::map<std::string, unsigned> _byCall;
    bool _loaded = false;
    std::string _status = "not logged in yet";
    std::string _lastServer;

    std::atomic<bool> _running { false };
    std::thread _thread;
};

    }
}
