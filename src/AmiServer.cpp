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
#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <fstream>
#include <sstream>

#include <nlohmann/json.hpp>

#include "kc1fsz-tools/Log.h"

#include "AmiServer.h"

using namespace std;
using json = nlohmann::json;

namespace kc1fsz {
    namespace amp {

// What ASL3's Asterisk (20) says
const char* AmiServer::BANNER = "Asterisk Call Manager/9.0.0\r\n";

static const size_t MAX_MESSAGE = 16384;

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

static string trim(const string& s) {
    size_t a = 0, b = s.size();
    while (a < b && isspace((unsigned char)s[a])) a++;
    while (b > a && isspace((unsigned char)s[b - 1])) b--;
    return s.substr(a, b - a);
}

static string lower(string s) {
    for (auto& c : s)
        c = (char)tolower((unsigned char)c);
    return s;
}

AmiServer::AmiServer(Log& log, const NodeCommands& commands, const StatsCounters& counters,
    const string& nodeNumber)
:   _log(log), _commands(commands), _counters(counters), _nodeNumber(nodeNumber) {
}

AmiServer::~AmiServer() {
    stop();
}

string AmiServer::_node() const {
    return _nodeNumber.empty() ? _counters.getNodeNumber() : _nodeNumber;
}

bool AmiServer::parsePermit(const string& p, User& u, string& err) {
    const string s = trim(p);
    if (s.find(':') != string::npos) {
        in6_addr a;
        if (inet_pton(AF_INET6, s.c_str(), &a) != 1) {
            err = "\"" + s + "\" isn't an IPv6 address (IPv6 networks aren't supported, only addresses)";
            return false;
        }
        char b[INET6_ADDRSTRLEN];
        inet_ntop(AF_INET6, &a, b, sizeof(b));
        u.permit6.push_back(b);
        return true;
    }
    string addr = s;
    unsigned bits = 32;
    const size_t slash = s.find('/');
    if (slash != string::npos) {
        addr = s.substr(0, slash);
        const string m = s.substr(slash + 1);
        if (m.empty() || m.size() > 2 || m.find_first_not_of("0123456789") != string::npos ||
            atoi(m.c_str()) > 32) {
            err = "\"" + s + "\" has a bad network size";
            return false;
        }
        bits = (unsigned)atoi(m.c_str());
    }
    in_addr a;
    if (inet_pton(AF_INET, addr.c_str(), &a) != 1) {
        err = "\"" + s + "\" isn't an IPv4 address or network";
        return false;
    }
    const uint32_t mask = bits == 0 ? 0 : (0xffffffffu << (32 - bits));
    u.permit4.push_back(make_pair(ntohl(a.s_addr) & mask, mask));
    return true;
}

bool AmiServer::permitted(const User& u, const string& ipIn) {
    if (u.anywhere)
        return true;
    string ip = ipIn;
    // An IPv4 client on an IPv6 socket
    if (ip.rfind("::ffff:", 0) == 0 && ip.find('.') != string::npos)
        ip = ip.substr(7);
    in_addr a4;
    if (inet_pton(AF_INET, ip.c_str(), &a4) == 1) {
        const uint32_t v = ntohl(a4.s_addr);
        for (const auto& n : u.permit4)
            if ((v & n.second) == n.first)
                return true;
        return false;
    }
    in6_addr a6;
    if (inet_pton(AF_INET6, ip.c_str(), &a6) == 1) {
        char b[INET6_ADDRSTRLEN];
        inet_ntop(AF_INET6, &a6, b, sizeof(b));
        return std::find(u.permit6.begin(), u.permit6.end(), string(b)) != u.permit6.end();
    }
    return false;
}

bool AmiServer::loadUsers(const string& path, string& err) {
    ifstream f(path);
    if (!f.is_open()) {
        err = "can't read " + path;
        return false;
    }
    vector<User> users;
    try {
        json doc = json::parse(f);
        if (!doc.is_object() || !doc.contains("users") || !doc["users"].is_array()) {
            err = path + " should be {\"users\": [{\"username\": ..., \"secret\": ...}]}";
            return false;
        }
        for (const auto& j : doc["users"]) {
            User u;
            if (!j.is_object() || !j.contains("username") || !j["username"].is_string() ||
                !j.contains("secret") || !j["secret"].is_string() ||
                j["username"].get<string>().empty() || j["secret"].get<string>().empty()) {
                err = path + ": each user needs a username and a secret";
                return false;
            }
            u.name = j["username"].get<string>();
            u.secret = j["secret"].get<string>();
            if (j.contains("write")) {
                if (!j["write"].is_boolean()) {
                    err = path + ": \"write\" of " + u.name + " is true or false";
                    return false;
                }
                u.write = j["write"].get<bool>();
            }
            if (j.contains("permit")) {
                if (!j["permit"].is_array()) {
                    err = path + ": \"permit\" of " + u.name + " is a list of addresses/networks";
                    return false;
                }
                u.anywhere = false;
                for (const auto& p : j["permit"]) {
                    string e;
                    if (!p.is_string() || !parsePermit(p.get<string>(), u, e)) {
                        err = path + ": " + u.name + ": " + (e.empty() ? "permit entries are strings" : e);
                        return false;
                    }
                }
            }
            users.push_back(u);
        }
    } catch (json::exception& ex) {
        err = path + " isn't valid: " + ex.what();
        return false;
    }
    if (users.empty()) {
        err = path + " has no users";
        return false;
    }
    _users = users;
    return true;
}

map<string, string> AmiServer::parse(const string& message) {
    map<string, string> h;
    istringstream ss(message);
    string line;
    while (getline(ss, line)) {
        const size_t c = line.find(':');
        if (c == string::npos)
            continue;
        const string key = lower(trim(line.substr(0, c)));
        if (key.empty() || h.count(key))
            continue;
        h[key] = trim(line.substr(c + 1));
    }
    return h;
}

static string reply(const map<string, string>& h, const string& response, const string& body) {
    string r = "Response: " + response + "\r\n";
    auto it = h.find("actionid");
    if (it != h.end() && !it->second.empty())
        r += "ActionID: " + it->second + "\r\n";
    return r + body + "\r\n";
}

// "a\nb\n" -> "Prefixa\r\nPrefixb\r\n"
static string lines(const string& text, const string& prefix) {
    string r;
    istringstream ss(text);
    string line;
    while (getline(ss, line)) {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        r += prefix + line + "\r\n";
    }
    return r;
}

string AmiServer::handle(Session& s, const map<string, string>& h) {
    auto get = [&h](const char* k) { auto it = h.find(k); return it == h.end() ? string() : it->second; };
    const string action = lower(get("action"));

    if (action.empty())
        return reply(h, "Error", "Message: Missing action in request\r\n");

    if (action == "login") {
        if (lower(get("authtype")) == "md5")
            return reply(h, "Error", "Message: Authentication type not supported\r\n");
        const string user = get("username"), secret = get("secret");
        for (const auto& u : _users) {
            if (u.name == user && u.secret == secret && permitted(u, s.peerIp)) {
                s.loggedIn = true;
                s.user = u;
                _log.info("AMI: %s logged in from %s", user.c_str(), s.peerIp.c_str());
                return reply(h, "Success", "Message: Authentication accepted\r\n");
            }
        }
        _log.info("AMI: login failed for \"%s\" from %s", user.c_str(), s.peerIp.c_str());
        s.close = true;
        return reply(h, "Error", "Message: Authentication failed\r\n");
    }
    if (action == "logoff") {
        s.close = true;
        return reply(h, "Goodbye", "Message: Thanks for all the fish.\r\n");
    }
    if (!s.loggedIn)
        return reply(h, "Error", "Message: Permission denied\r\n");

    if (action == "ping")
        return reply(h, "Success", "Ping: Pong\r\nTimestamp: " + to_string((long long)time(nullptr)) +
            ".000000\r\n");

    if (action == "command") {
        const string cmd = get("command");
        const string out = _commands.execute(cmd, s.user.write);
        const bool bad = out.rfind("No such command", 0) == 0;
        return reply(h, bad ? "Error" : "Success", "Message: Command output follows\r\n" + lines(out, "Output: "));
    }

    if (action == "rptstatus") {
        const string node = get("node");
        const string what = lower(get("command"));
        if (node.empty() || node != _node())
            return reply(h, "Error", "Message: RptStatus unknown or missing node\r\n");
        const auto st = _counters.getNodeStatus();
        if (what == "xstat")
            return reply(h, "Success", lines(NodeCommands::formatXStat(node, st, time(nullptr)), ""));
        if (what == "sawstat")
            return reply(h, "Success", lines(NodeCommands::formatSawStat(node, st, time(nullptr)), ""));
        return reply(h, "Error", "Message: RptStatus invalid command\r\n");
    }

    return reply(h, "Error", "Message: Invalid/unknown command\r\n");
}

// ----- Network --------------------------------------------------------------

bool AmiServer::start(const string& bind, string& err) {
    stop();
    // host:port, [v6]:port
    string host, port;
    if (!bind.empty() && bind[0] == '[') {
        const size_t e = bind.find(']');
        if (e == string::npos || e + 2 > bind.size() || bind[e + 1] != ':') {
            err = "\"" + bind + "\" should be [address]:port";
            return false;
        }
        host = bind.substr(1, e - 1);
        port = bind.substr(e + 2);
    } else {
        const size_t c = bind.rfind(':');
        if (c == string::npos) {
            err = "\"" + bind + "\" should be address:port";
            return false;
        }
        host = bind.substr(0, c);
        port = bind.substr(c + 1);
    }
    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = AI_PASSIVE | AI_NUMERICHOST | AI_NUMERICSERV;
    struct addrinfo* res = nullptr;
    if (getaddrinfo(host.empty() ? nullptr : host.c_str(), port.c_str(), &hints, &res) != 0 || !res) {
        err = "\"" + bind + "\" isn't an address and port";
        return false;
    }
    _listenFd = socket(res->ai_family, SOCK_STREAM, 0);
    if (_listenFd < 0) {
        err = string("socket: ") + strerror(errno);
        freeaddrinfo(res);
        return false;
    }
    int one = 1;
    setsockopt(_listenFd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    if (res->ai_family == AF_INET6) {
        int zero = 0;
        setsockopt(_listenFd, IPPROTO_IPV6, IPV6_V6ONLY, &zero, sizeof(zero));
    }
    if (::bind(_listenFd, res->ai_addr, res->ai_addrlen) != 0 || listen(_listenFd, 8) != 0) {
        err = "can't listen on " + bind + ": " + strerror(errno);
        close(_listenFd);
        _listenFd = -1;
        freeaddrinfo(res);
        return false;
    }
    freeaddrinfo(res);
    _running = true;
    _thread = thread([this]() { _acceptLoop(); });
    return true;
}

void AmiServer::stop() {
    if (!_running)
        return;
    _running = false;
    if (_thread.joinable())
        _thread.join();
    {
        lock_guard<mutex> g(_connMutex);
        for (int fd : _connFds)
            shutdown(fd, SHUT_RDWR);
    }
    for (auto& c : _conns)
        if (c.thread.joinable())
            c.thread.join();
    _conns.clear();
    if (_listenFd >= 0) {
        close(_listenFd);
        _listenFd = -1;
    }
}

void AmiServer::_acceptLoop() {
    while (_running) {
        struct pollfd p = { _listenFd, POLLIN, 0 };
        if (poll(&p, 1, 250) <= 0)
            continue;
        sockaddr_storage peer;
        socklen_t len = sizeof(peer);
        const int fd = accept(_listenFd, (sockaddr*)&peer, &len);
        if (fd < 0)
            continue;
        char ip[INET6_ADDRSTRLEN] = { 0 };
        if (peer.ss_family == AF_INET)
            inet_ntop(AF_INET, &((sockaddr_in*)&peer)->sin_addr, ip, sizeof(ip));
        else if (peer.ss_family == AF_INET6)
            inet_ntop(AF_INET6, &((sockaddr_in6*)&peer)->sin6_addr, ip, sizeof(ip));
        // Connections that have ended
        for (auto it = _conns.begin(); it != _conns.end(); ) {
            if (*it->done) {
                it->thread.join();
                it = _conns.erase(it);
            } else
                ++it;
        }
        lock_guard<mutex> g(_connMutex);
        if (_connFds.size() >= 16) {
            close(fd);
            continue;
        }
        _connFds.push_back(fd);
        Conn c;
        c.done = make_shared<atomic<bool>>(false);
        auto done = c.done;
        const string peerIp = ip;
        c.thread = thread([this, fd, peerIp, done]() { _serve(fd, peerIp); *done = true; });
        _conns.push_back(std::move(c));
    }
}

void AmiServer::_serve(int fd, string peerIp) {
    Session s;
    s.peerIp = peerIp;
    // A client that logs in then says nothing for a long time is dropped
    struct timeval tv = { 600, 0 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    struct timeval wtv = { 10, 0 };
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &wtv, sizeof(wtv));
    auto send = [fd](const string& r) {
        size_t sent = 0;
        while (sent < r.size()) {
            const ssize_t n = ::send(fd, r.data() + sent, r.size() - sent, MSG_NOSIGNAL);
            if (n <= 0)
                return false;
            sent += n;
        }
        return true;
    };
    send(BANNER);
    string buf;
    char b[2048];
    while (_running && !s.close) {
        // A message ends at a blank line
        size_t end = buf.find("\r\n\r\n");
        size_t skip = 4;
        if (end == string::npos) {
            end = buf.find("\n\n");
            skip = 2;
        }
        if (end == string::npos) {
            if (buf.size() > MAX_MESSAGE)
                break;
            const ssize_t n = recv(fd, b, sizeof(b), 0);
            if (n <= 0)
                break;
            buf.append(b, n);
            continue;
        }
        const string msg = buf.substr(0, end);
        buf.erase(0, end + skip);
        if (trim(msg).empty())
            continue;
        string r;
        try {
            r = handle(s, parse(msg));
        } catch (...) {
            r = "Response: Error\r\nMessage: Internal error\r\n\r\n";
        }
        if (!send(r))
            break;
    }
    if (s.loggedIn)
        _log.info("AMI: %s from %s disconnected", s.user.name.c_str(), peerIp.c_str());
    lock_guard<mutex> g(_connMutex);
    _connFds.erase(std::remove(_connFds.begin(), _connFds.end(), fd), _connFds.end());
    close(fd);
}

    }
}
