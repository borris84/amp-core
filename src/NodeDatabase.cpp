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
#include <chrono>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <vector>

#include <curl/curl.h>

#include "kc1fsz-tools/Log.h"

#include "NodeDatabase.h"

using namespace std;

namespace kc1fsz {
    namespace amp {

static const unsigned REFRESH_SEC = 24 * 3600;
static const unsigned RETRY_SEC = 3600;

NodeDatabase::NodeDatabase(Log& log) : _log(log) {
}

NodeDatabase::~NodeDatabase() {
    stop();
}

bool NodeDatabase::loadFile(const string& path) {
    ifstream f(path);
    if (!f.is_open())
        return false;
    map<string, Info> nodes;
    string line;
    while (getline(f, line)) {
        // number|call|description|location
        vector<string> p;
        string cur;
        for (char c : line) {
            if (c == '|') { p.push_back(cur); cur.clear(); }
            else if (c != '\r') cur += c;
        }
        p.push_back(cur);
        if (p.size() < 2 || p[0].empty())
            continue;
        Info i;
        i.call = p[1];
        i.desc = p.size() > 2 ? p[2] : "";
        i.loc = p.size() > 3 ? p[3] : "";
        nodes[p[0]] = i;
    }
    lock_guard<mutex> g(_mutex);
    _nodes.swap(nodes);
    return true;
}

bool NodeDatabase::find(const string& node, Info& info) const {
    lock_guard<mutex> g(_mutex);
    auto it = _nodes.find(node);
    if (it == _nodes.end())
        return false;
    info = it->second;
    return true;
}

size_t NodeDatabase::size() const {
    lock_guard<mutex> g(_mutex);
    return _nodes.size();
}

void NodeDatabase::start(const string& path, const string& url) {
    _path = path;
    _url = url;
    if (loadFile(_path))
        _log.info("Node list: %u nodes from %s", (unsigned)size(), _path.c_str());
    if (_url.empty())
        return;
    _running = true;
    _thread = thread([this]() { _run(); });
}

void NodeDatabase::stop() {
    _running = false;
    if (_thread.joinable())
        _thread.join();
}

static size_t writeTo(void* data, size_t size, size_t n, void* user) {
    static_cast<string*>(user)->append(static_cast<char*>(data), size * n);
    return size * n;
}

bool NodeDatabase::_fetch(string& err) {
    CURL* curl = curl_easy_init();
    if (!curl) {
        err = "no curl";
        return false;
    }
    string body;
    curl_easy_setopt(curl, CURLOPT_URL, _url.c_str());
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, writeTo);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &body);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 120L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "amp-hub");
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    const CURLcode rc = curl_easy_perform(curl);
    long code = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
    curl_easy_cleanup(curl);
    if (rc != CURLE_OK || code != 200 || body.find('|') == string::npos) {
        err = rc != CURLE_OK ? curl_easy_strerror(rc) : "HTTP " + to_string(code);
        return false;
    }
    const string tmp = _path + ".tmp";
    {
        ofstream f(tmp, ios::binary);
        f << body;
        if (!f.good()) {
            err = "can't write " + tmp;
            return false;
        }
    }
    if (rename(tmp.c_str(), _path.c_str()) != 0) {
        err = "can't replace " + _path;
        return false;
    }
    return loadFile(_path);
}

void NodeDatabase::_run() {
    unsigned waitSec = 5;
    while (_running) {
        for (unsigned i = 0; i < waitSec * 10 && _running; i++)
            this_thread::sleep_for(chrono::milliseconds(100));
        if (!_running)
            break;
        string err;
        if (_fetch(err)) {
            _log.info("Node list: %u nodes from %s", (unsigned)size(), _url.c_str());
            waitSec = REFRESH_SEC;
        } else {
            _log.info("Node list not fetched from %s: %s", _url.c_str(), err.c_str());
            waitSec = RETRY_SEC;
        }
    }
}

    }
}
