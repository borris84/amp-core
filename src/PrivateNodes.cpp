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
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netdb.h>
#include <sys/socket.h>
#endif
#include <sys/stat.h>

#include <chrono>
#include <cstdio>
#include <fstream>

#include <nlohmann/json.hpp>

#include "kc1fsz-tools/Log.h"

#include "IAX2Util.h"
#include "PrivateNodes.h"

using namespace std;

namespace kc1fsz {
    namespace amp {

static const unsigned RESOLVE_SEC = 300;

static bool validNode(const string& n) {
    if (n.empty() || n.size() > 15)
        return false;
    for (char c : n)
        if (!isdigit((unsigned char)c))
            return false;
    return true;
}

PrivateNodes::PrivateNodes(Log& log) : _log(log) {
}

PrivateNodes::~PrivateNodes() {
    stop();
}

bool PrivateNodes::normalize(const string& in, string& uri, string& err) {
    uri = in.rfind("iax:", 0) == 0 ? in : "iax:" + in;
    const IAXURIParameters p = parseIAXURI(uri.c_str());
    if (p.hostname[0] == 0 || p.number[0] == 0) {
        err = "\"" + in + "\" should be like radio@192.0.2.5:4569/1999,NONE";
        return false;
    }
    return true;
}

string PrivateNodes::_stamp(const string& path) {
    struct stat st;
    if (stat(path.c_str(), &st) != 0)
        return "";
    return to_string((long long)st.st_mtime) + "/" + to_string((long long)st.st_size);
}

bool PrivateNodes::load(const string& path, string& err) {
    {
        lock_guard<mutex> g(_mutex);
        _path = path;
        if (!_loadLocked(err))
            return false;
    }
    _resolveNow = true;
    return true;
}

bool PrivateNodes::_loadLocked(string& err) {
    _fileStamp = _stamp(_path);
    ifstream f(_path);
    if (!f.is_open()) {
        // (no file yet: no private nodes)
        _nodes.clear();
        return true;
    }
    nlohmann::json j;
    try {
        j = nlohmann::json::parse(f);
    } catch (const std::exception& ex) {
        err = _path + " isn't valid: " + ex.what();
        return false;
    }
    map<string, string> nodes;
    if (j.contains("nodes") && j["nodes"].is_object())
        for (auto it = j["nodes"].begin(); it != j["nodes"].end(); ++it) {
            string uri, e;
            if (!validNode(it.key()) || !it.value().is_string() ||
                !normalize(it.value().get<string>(), uri, e)) {
                err = _path + ": " + it.key() + " isn't a node number and a URI" +
                    (e.empty() ? "" : " (" + e + ")");
                return false;
            }
            nodes[it.key()] = uri;
        }
    _nodes.swap(nodes);
    return true;
}

bool PrivateNodes::_saveLocked(string& err) {
    nlohmann::json j;
    j["nodes"] = nlohmann::json::object();
    for (const auto& n : _nodes)
        j["nodes"][n.first] = n.second;
    const string tmp = _path + ".tmp";
    {
        ofstream f(tmp);
        f << j.dump(2, ' ', false, nlohmann::json::error_handler_t::replace) << "\n";
        if (!f.good()) {
            err = "can't write " + tmp;
            return false;
        }
    }
    if (rename(tmp.c_str(), _path.c_str()) != 0) {
        err = "can't replace " + _path;
        return false;
    }
    _fileStamp = _stamp(_path);
    return true;
}

bool PrivateNodes::reloadIfChanged(string& err) {
    lock_guard<mutex> g(_mutex);
    if (_path.empty())
        return false;
    const string st = _stamp(_path);
    if (st == _fileStamp)
        return false;
    if (!_loadLocked(err)) {
        // (not again until it changes)
        _fileStamp = st;
        return false;
    }
    _resolveNow = true;
    return true;
}

bool PrivateNodes::lookup(const string& node, string& uri) const {
    lock_guard<mutex> g(_mutex);
    auto it = _nodes.find(node);
    if (it == _nodes.end())
        return false;
    uri = it->second;
    return true;
}

bool PrivateNodes::has(const string& node) const {
    lock_guard<mutex> g(_mutex);
    return _nodes.count(node) > 0;
}

bool PrivateNodes::fromAddress(const string& node, const string& ip) const {
    lock_guard<mutex> g(_mutex);
    auto it = _addrs.find(node);
    return it != _addrs.end() && it->second.count(ip) > 0;
}

bool PrivateNodes::address(const string& node, string& ip) const {
    lock_guard<mutex> g(_mutex);
    auto it = _addrs.find(node);
    if (it == _addrs.end() || it->second.empty())
        return false;
    ip = *it->second.begin();
    return true;
}

map<string, string> PrivateNodes::all() const {
    lock_guard<mutex> g(_mutex);
    return _nodes;
}

bool PrivateNodes::put(const string& node, const string& in, string& err) {
    string uri;
    if (!validNode(node)) {
        err = node + " isn't a node number";
        return false;
    }
    if (!normalize(in, uri, err))
        return false;
    {
        lock_guard<mutex> g(_mutex);
        _nodes[node] = uri;
        if (!_saveLocked(err))
            return false;
    }
    _resolveNow = true;
    return true;
}

bool PrivateNodes::del(const string& node, string& err) {
    lock_guard<mutex> g(_mutex);
    if (!_nodes.erase(node)) {
        err = node + " isn't a private node";
        return false;
    }
    _addrs.erase(node);
    return _saveLocked(err);
}

// Looks the hosts up (on the thread, never with the lock held)
void PrivateNodes::_resolveAll() {
    const map<string, string> nodes = all();
    map<string, set<string>> addrs;
    for (const auto& n : nodes) {
        const IAXURIParameters p = parseIAXURI(n.second.c_str());
        set<string> s;
        in_addr a;
        if (inet_pton(AF_INET, p.hostname, &a) == 1)
            s.insert(p.hostname);
        else {
            addrinfo hints {};
            hints.ai_family = AF_INET;
            hints.ai_socktype = SOCK_DGRAM;
            addrinfo* res = nullptr;
            if (getaddrinfo(p.hostname, nullptr, &hints, &res) == 0) {
                for (addrinfo* r = res; r; r = r->ai_next) {
                    char b[INET_ADDRSTRLEN];
                    inet_ntop(AF_INET, &((sockaddr_in*)r->ai_addr)->sin_addr, b, sizeof(b));
                    s.insert(b);
                }
                freeaddrinfo(res);
            } else
                _log.info("Private node %s: can't find %s", n.first.c_str(), p.hostname);
        }
        addrs[n.first] = s;
    }
    lock_guard<mutex> g(_mutex);
    _addrs.swap(addrs);
}

void PrivateNodes::start() {
    if (_running)
        return;
    _running = true;
    _resolveAll();
    _thread = thread([this]() { _run(); });
}

void PrivateNodes::stop() {
    _running = false;
    if (_thread.joinable())
        _thread.join();
}

void PrivateNodes::_run() {
    unsigned tenths = 0;
    while (_running) {
        this_thread::sleep_for(chrono::milliseconds(100));
        if (_resolveNow.exchange(false) || ++tenths >= RESOLVE_SEC * 10) {
            tenths = 0;
            _resolveAll();
        }
    }
}

string PrivateNodes::command(const vector<string>& a, bool canChange) {
    if (a.empty() || a[0] == "show") {
        const map<string, string> nodes = all();
        if (nodes.empty())
            return "No private nodes\n";
        string o;
        for (const auto& n : nodes) {
            string addrs;
            {
                lock_guard<mutex> g(_mutex);
                auto it = _addrs.find(n.first);
                if (it != _addrs.end())
                    for (const auto& ip : it->second)
                        addrs += (addrs.empty() ? "" : " ") + ip;
            }
            o += n.first + " " + n.second + " (" + (addrs.empty() ? "address not known" : addrs) + ")\n";
        }
        return o;
    }
    if (!canChange)
        return "The private nodes can't be changed from here\n";
    string err;
    if (a[0] == "put" && a.size() == 3) {
        if (!put(a[1], a[2], err))
            return err + "\n";
        _log.info("Private node %s: %s", a[1].c_str(), a[2].c_str());
        return "Private node " + a[1] + " is at " + a[2] + "\n";
    }
    if (a[0] == "del" && a.size() == 2) {
        if (!del(a[1], err))
            return err + "\n";
        _log.info("Private node %s removed", a[1].c_str());
        return "Private node " + a[1] + " removed\n";
    }
    return "private [show] | private put <node> <user@host:port/node,secret> | private del <node>\n";
}

    }
}
