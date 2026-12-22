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
#include <arpa/inet.h>
#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <cstring>
#include <ctime>
#include <sstream>

#include "kc1fsz-tools/Log.h"

#include "EchoLinkDirectory.h"

using namespace std;

namespace kc1fsz {
    namespace amp {

// How often we log in again (the directory drops stations it hasn't heard
// from in a while; EchoLink's own software logs in every few minutes)
static const unsigned LOGIN_SEC = 360;
// After a failure
static const unsigned RETRY_SEC = 60;
static const int IO_TIMEOUT_MS = 20000;

static string upper(const string& s) {
    string o;
    for (char c : s)
        o += (char)toupper((unsigned char)c);
    return o;
}

EchoLinkDirectory::EchoLinkDirectory(Log& log) : _log(log) {
}

EchoLinkDirectory::~EchoLinkDirectory() {
    stop();
}

void EchoLinkDirectory::configure(const string& call, const string& password,
    const string& location, const vector<string>& servers, int port, unsigned listRefreshSec) {
    _call = upper(call);
    _password = password;
    _location = location;
    _servers = servers;
    _port = port;
    _listRefreshSec = listRefreshSec < 60 ? 60 : listRefreshSec;
}

void EchoLinkDirectory::start() {
    if (_running)
        return;
    _running = true;
    _thread = thread([this]() { _run(); });
}

void EchoLinkDirectory::stop() {
    _running = false;
    if (_thread.joinable())
        _thread.join();
}

void EchoLinkDirectory::setStationCount(unsigned connected, unsigned max) {
    const bool wasFull = _max && _connected >= _max;
    const bool full = max && connected >= max;
    if (connected != _connected || max != _max) {
        _connected = connected;
        _max = max;
        // A change between ONLINE and BUSY is told right away, the count with
        // the next login
        if (wasFull != full)
            _countChanged = true;
    }
}

bool EchoLinkDirectory::findById(unsigned id, Station& s) const {
    lock_guard<mutex> g(_mutex);
    auto it = _byId.find(id);
    if (it == _byId.end())
        return false;
    s = it->second;
    return true;
}

bool EchoLinkDirectory::findByCall(const string& call, Station& s) const {
    lock_guard<mutex> g(_mutex);
    auto it = _byCall.find(upper(call));
    if (it == _byCall.end())
        return false;
    auto st = _byId.find(it->second);
    if (st == _byId.end())
        return false;
    s = st->second;
    return true;
}

bool EchoLinkDirectory::check(const string& call, const string& ip, Station& s) const {
    return findByCall(call, s) && s.ip == ip;
}

bool EchoLinkDirectory::loaded() const {
    lock_guard<mutex> g(_mutex);
    return _loaded;
}

size_t EchoLinkDirectory::size() const {
    lock_guard<mutex> g(_mutex);
    return _byId.size();
}

string EchoLinkDirectory::status() const {
    lock_guard<mutex> g(_mutex);
    return _status;
}

string EchoLinkDirectory::loginCommand(const string& call, const string& password,
    const string& state, const string& location, const string& hhmm) {
    string version = state == "ONLINE" ? "3.38" : "3.40";
    string s = "l" + call + "\xac\xac" + password + "\r";
    if (state == "OFF")
        s += "OFF-V3.40\r";
    else
        s += state + version + "(" + hhmm + ")\r";
    return s + location + "\r";
}

bool EchoLinkDirectory::parseList(const string& text) {
    // Lines (the end of each is "\n"; a "\r" before it is dropped)
    vector<string> lines;
    {
        string cur;
        for (char c : text) {
            if (c == '\n') {
                if (!cur.empty() && cur.back() == '\r')
                    cur.pop_back();
                lines.push_back(cur);
                cur.clear();
            } else
                cur += c;
        }
        if (!cur.empty())
            lines.push_back(cur);
    }
    if (lines.size() < 2 || lines[0] != "@@@")
        return false;
    map<unsigned, Station> byId;
    map<string, unsigned> byCall;
    size_t i = 2;
    while (i + 3 < lines.size() && lines[i] != "+++") {
        Station s;
        s.call = upper(lines[i]);
        s.desc = lines[i + 1];
        s.id = (unsigned)strtoul(lines[i + 2].c_str(), nullptr, 10);
        s.ip = lines[i + 3];
        i += 4;
        // ("." and " " are messages from the directory, not stations)
        if (s.call.empty() || s.call == "." || s.call == " " || s.id == 0)
            continue;
        byCall[s.call] = s.id;
        byId[s.id] = std::move(s);
    }
    lock_guard<mutex> g(_mutex);
    _byId.swap(byId);
    _byCall.swap(byCall);
    _loaded = true;
    return true;
}

// Connects to one of the servers, sends the command and reads the reply
bool EchoLinkDirectory::_exchange(const string& cmd, string& reply, bool untilOk, string& err) {
    reply.clear();
    for (const string& server : _servers) {
        addrinfo hints {};
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_STREAM;
        addrinfo* res = nullptr;
        const string port = to_string(_port);
        if (getaddrinfo(server.c_str(), port.c_str(), &hints, &res) != 0 || !res) {
            err = "can't find " + server;
            continue;
        }
        int fd = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
        if (fd < 0) {
            freeaddrinfo(res);
            err = "no socket";
            continue;
        }
        timeval tv { IO_TIMEOUT_MS / 1000, 0 };
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
        const int rc = connect(fd, res->ai_addr, res->ai_addrlen);
        freeaddrinfo(res);
        if (rc != 0) {
            err = "can't connect to " + server + ": " + strerror(errno);
            ::close(fd);
            continue;
        }
        if (send(fd, cmd.data(), cmd.size(), 0) != (ssize_t)cmd.size()) {
            err = "can't send to " + server;
            ::close(fd);
            continue;
        }
        char buf[8192];
        bool ok = true;
        while (_running) {
            const ssize_t n = recv(fd, buf, sizeof(buf), 0);
            if (n == 0)
                break;
            if (n < 0) {
                ok = false;
                err = server + " didn't answer";
                break;
            }
            reply.append(buf, n);
            if (untilOk && reply.size() >= 2)
                break;
            if (!untilOk && reply.find("+++") != string::npos)
                break;
            if (reply.size() > 16 * 1024 * 1024) {
                ok = false;
                err = server + ": too much";
                break;
            }
        }
        ::close(fd);
        if (ok) {
            lock_guard<mutex> g(_mutex);
            _lastServer = server;
            return true;
        }
    }
    if (_servers.empty())
        err = "no directory servers";
    return false;
}

bool EchoLinkDirectory::_login(string& err) {
    const time_t t = time(nullptr);
    tm tmv;
    localtime_r(&t, &tmv);
    char hhmm[8];
    strftime(hhmm, sizeof(hhmm), "%H:%M", &tmv);
    const unsigned c = _connected, m = _max;
    const string state = (m && c >= m) ? "BUSY" : "ONLINE";
    string location = _location;
    if (m)
        location += " [" + to_string(c) + "/" + to_string(m) + "]";
    string reply;
    if (!_exchange(loginCommand(_call, _password, state, location, hhmm), reply, true, err))
        return false;
    if (reply.compare(0, 2, "OK") != 0) {
        // (ex: "BAD PASSWORD", "NO")
        string r;
        for (char ch : reply)
            if (isprint((unsigned char)ch)) r += ch;
        err = "the directory said: " + (r.empty() ? string("nothing") : r);
        return false;
    }
    lock_guard<mutex> g(_mutex);
    _status = "logged in as " + _call + " (" + state + ") to " + _lastServer + " at " + hhmm;
    return true;
}

bool EchoLinkDirectory::_fetch(string& err) {
    string reply;
    if (!_exchange("s", reply, false, err))
        return false;
    if (!parseList(reply)) {
        err = "not a station list";
        return false;
    }
    return true;
}

void EchoLinkDirectory::_run() {
    using clk = chrono::steady_clock;
    // (0: now)
    clk::time_point nextLogin {}, nextList {};
    bool loggedIn = false;
    while (_running) {
        const auto now = clk::now();
        if (now >= nextLogin || _countChanged.exchange(false)) {
            string err;
            if (_login(err)) {
                if (!loggedIn)
                    _log.info("EchoLink: %s", status().c_str());
                loggedIn = true;
                nextLogin = now + chrono::seconds(LOGIN_SEC);
            } else {
                _log.info("EchoLink: login failed: %s", err.c_str());
                {
                    lock_guard<mutex> g(_mutex);
                    _status = "not logged in: " + err;
                }
                loggedIn = false;
                nextLogin = now + chrono::seconds(RETRY_SEC);
            }
        }
        if (now >= nextList) {
            string err;
            const bool first = !loaded();
            if (_fetch(err)) {
                if (first)
                    _log.info("EchoLink: %u stations in the directory", (unsigned)size());
                nextList = now + chrono::seconds(_listRefreshSec);
            } else {
                _log.info("EchoLink: station list not fetched: %s", err.c_str());
                nextList = now + chrono::seconds(RETRY_SEC);
            }
        }
        for (unsigned i = 0; i < 10 && _running && !_countChanged; i++)
            this_thread::sleep_for(chrono::milliseconds(100));
    }
    // Tell the directory we're gone
    if (loggedIn) {
        string err, reply;
        _running = true;
        const time_t t = time(nullptr);
        tm tmv;
        localtime_r(&t, &tmv);
        char hhmm[8];
        strftime(hhmm, sizeof(hhmm), "%H:%M", &tmv);
        _exchange(loginCommand(_call, _password, "OFF", _location, hhmm), reply, true, err);
        _running = false;
    }
}

    }
}
