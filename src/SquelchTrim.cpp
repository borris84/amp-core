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
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>

#include <cctype>
#include <fstream>
#include <sstream>

#include <nlohmann/json.hpp>

#include "SquelchTrim.h"

using namespace std;
using json = nlohmann::json;

namespace kc1fsz {
    namespace amp {

bool SquelchTrim::validNode(const string& node) {
    if (node.empty() || node.size() > 15)
        return false;
    for (char c : node)
        if (!isalnum((unsigned char)c) && c != '-' && c != '_')
            return false;
    return true;
}

unsigned SquelchTrim::get(const string& node) const {
    lock_guard<mutex> g(_mutex);
    auto it = _trims.find(node);
    return it == _trims.end() ? 0 : it->second;
}

map<string, unsigned> SquelchTrim::all() const {
    lock_guard<mutex> g(_mutex);
    return _trims;
}

bool SquelchTrim::set(const string& node, unsigned ms, string& err) {
    if (!validNode(node)) {
        err = "\"" + node + "\" isn't a node number or call sign";
        return false;
    }
    if (ms > MAX_MS) {
        err = "the trim can be up to " + to_string(MAX_MS) + " ms";
        return false;
    }
    lock_guard<mutex> g(_mutex);
    if (ms == 0)
        _trims.erase(node);
    else 
        _trims[node] = ms;
    string saveErr;
    if (!_save(saveErr))
        err = "changed, but not saved: " + saveErr;
    return true;
}

bool SquelchTrim::load(const string& path, string& err) {
    lock_guard<mutex> g(_mutex);
    _path = path;
    _trims.clear();
    ifstream f(path);
    if (!f.is_open()) {
        // Not there yet is fine
        if (errno == ENOENT || access(path.c_str(), F_OK) != 0)
            return true;
        err = "can't read " + path;
        return false;
    }
    try {
        json doc = json::parse(f);
        if (!doc.is_object() || !doc.contains("trims") || !doc["trims"].is_object()) {
            err = path + " should be {\"trims\": {\"node\": ms}}";
            return false;
        }
        for (auto it = doc["trims"].begin(); it != doc["trims"].end(); ++it) {
            if (!validNode(it.key()) || !it.value().is_number_integer() || it.value().get<int>() < 0 || 
                it.value().get<int>() > (int)MAX_MS) {
                err = path + ": the trim of \"" + it.key() + "\" isn't right (0 to " + to_string(MAX_MS) + " ms)";
                _trims.clear();
                return false;
            }
            if (it.value().get<int>() > 0)
                _trims[it.key()] = it.value().get<unsigned>();
        }
    } catch (json::exception& ex) {
        err = path + " isn't valid: " + ex.what();
        _trims.clear();
        return false;
    }
    return true;
}

// Written to a new file that then replaces the old one, so that a crash in the middle
// can't leave half of one
bool SquelchTrim::_save(string& err) const {
    if (_path.empty())
        return true;
    json doc;
    doc["trims"] = json::object();
    for (const auto& t : _trims)
        doc["trims"][t.first] = t.second;
    const string tmp = _path + ".tmp";
    {
        ofstream f(tmp);
        if (!f.is_open()) {
            err = "can't write " + tmp + ": " + strerror(errno);
            return false;
        }
        f << doc.dump(2) << endl;
        if (!f.good()) {
            err = "can't write " + tmp;
            return false;
        }
    }
    if (rename(tmp.c_str(), _path.c_str()) != 0) {
        err = string("can't replace ") + _path + ": " + strerror(errno);
        return false;
    }
    return true;
}

    }
}
