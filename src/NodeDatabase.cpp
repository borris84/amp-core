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
#include <fstream>
#include <vector>

#include "kc1fsz-tools/Log.h"

#include "NodeDatabase.h"

using namespace std;

namespace kc1fsz {
    namespace amp {

NodeDatabase::NodeDatabase(Log& log) : _log(log), _refresher(log) {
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

bool NodeDatabase::isComplete(const string& node) const {
    lock_guard<mutex> g(_mutex);
    auto it = _nodes.find(node);
    if (it == _nodes.end())
        return false;
    // (the longer ones that start with it come right after it)
    ++it;
    return it == _nodes.end() || !it->first.starts_with(node);
}

size_t NodeDatabase::size() const {
    lock_guard<mutex> g(_mutex);
    return _nodes.size();
}

void NodeDatabase::start(const string& path, const string& url) {
    FileRefresher::Config c;
    c.name = "Node list";
    c.what = "node list";
    c.path = path;
    c.url = url;
    c.looksRight = [](const string& body) { return body.find('|') != string::npos; };
    c.load = [this](const string& p) {
        if (!loadFile(p))
            return false;
        _log.info("Node list: %u nodes from %s", (unsigned)size(), p.c_str());
        return true;
    };
    _refresher.start(c);
}

void NodeDatabase::stop() {
    _refresher.stop();
}

    }
}
