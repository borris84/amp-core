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
#include <stdio.h>
#include <sys/stat.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>

#include <cctype>
#include <cstdint>
#include <fstream>

#include <nlohmann/json.hpp>

#include "NodeLists.h"

using namespace std;
using json = nlohmann::json;

namespace kc1fsz {
    namespace amp {

bool NodeLists::validFamily(const string& f) {
    return f == "allowlist" || f == "denylist" || f == "bridgeignore";
}

bool NodeLists::validEntry(const string& e) {
    if (e.empty() || e.size() > 32)
        return false;
    for (char c : e)
        if (!isalnum((unsigned char)c) && c != '-' && c != '_' && c != '/')
            return false;
    return true;
}

bool NodeLists::parsePolicy(const string& s, Policy& p) {
    string l;
    for (char c : s)
        l += (char)tolower((unsigned char)c);
    if (l == "open") { p = Policy::OPEN; return true; }
    if (l == "allowlist") { p = Policy::ALLOWLIST; return true; }
    return false;
}

// Call signs match without regard to case; node numbers are digits anyway
string NodeLists::_key(const string& entry) {
    string k;
    for (char c : entry)
        k += (char)toupper((unsigned char)c);
    return k;
}

bool NodeLists::has(const string& family, const string& entry) const {
    lock_guard<mutex> g(_mutex);
    auto f = _lists.find(family);
    if (f == _lists.end())
        return false;
    const string k = _key(entry);
    for (const auto& e : f->second)
        if (_key(e.first) == k)
            return true;
    return false;
}

bool NodeLists::admits(bool app, const string& who, string& why) const {
    const string what = app ? "user " + who : "node " + who;
    if (has("denylist", who)) {
        why = what + " is on the denylist";
        return false;
    }
    const Policy p = app ? getAppPolicy() : getNodePolicy();
    if (p == Policy::ALLOWLIST && !has("allowlist", who)) {
        why = what + " isn't on the allowlist";
        return false;
    }
    return true;
}

map<string, string> NodeLists::get(const string& family) const {
    lock_guard<mutex> g(_mutex);
    auto f = _lists.find(family);
    return f == _lists.end() ? map<string, string>() : f->second;
}

vector<string> NodeLists::families() const {
    lock_guard<mutex> g(_mutex);
    vector<string> v;
    for (const auto& f : _lists)
        v.push_back(f.first);
    return v;
}

bool NodeLists::put(const string& family, const string& entry, const string& reason, string& err) {
    if (!validFamily(family)) {
        err = "\"" + family + "\" isn't a list (allowlist, denylist, bridgeignore)";
        return false;
    }
    if (!validEntry(entry)) {
        err = "\"" + entry + "\" isn't a node number or call sign";
        return false;
    }
    lock_guard<mutex> g(_mutex);
    auto& list = _lists[family];
    // (the same entry in other case is replaced)
    for (auto it = list.begin(); it != list.end(); )
        it = _key(it->first) == _key(entry) ? list.erase(it) : std::next(it);
    list[entry] = reason.substr(0, 200);
    string e;
    if (!_save(e))
        err = "changed, but not saved: " + e;
    return true;
}

bool NodeLists::del(const string& family, const string& entry, string& err) {
    lock_guard<mutex> g(_mutex);
    auto f = _lists.find(family);
    if (f == _lists.end())
        return false;
    bool found = false;
    for (auto it = f->second.begin(); it != f->second.end(); ) {
        if (_key(it->first) == _key(entry)) {
            it = f->second.erase(it);
            found = true;
        } else
            ++it;
    }
    if (!found)
        return false;
    if (f->second.empty())
        _lists.erase(f);
    string e;
    if (!_save(e))
        err = "changed, but not saved: " + e;
    return true;
}

unsigned NodeLists::deltree(const string& family, string& err) {
    lock_guard<mutex> g(_mutex);
    auto f = _lists.find(family);
    if (f == _lists.end())
        return 0;
    const unsigned n = f->second.size();
    _lists.erase(f);
    string e;
    if (!_save(e))
        err = "changed, but not saved: " + e;
    return n;
}

bool NodeLists::replace(const string& family, const map<string, string>& entries, string& err) {
    if (!validFamily(family)) {
        err = "\"" + family + "\" isn't a list";
        return false;
    }
    for (const auto& e : entries)
        if (!validEntry(e.first)) {
            err = "\"" + e.first + "\" isn't a node number or call sign";
            return false;
        }
    lock_guard<mutex> g(_mutex);
    if (entries.empty())
        _lists.erase(family);
    else
        _lists[family] = entries;
    string e;
    if (!_save(e))
        err = "changed, but not saved: " + e;
    return true;
}

string NodeLists::fingerprintOf(const map<string, map<string, string>>& lists) {
    // FNV-1a, 64 bit (amp-central computes the same)
    uint64_t h = 1469598103934665603ULL;
    auto add = [&h](const string& s) {
        for (unsigned char c : s) {
            h ^= c;
            h *= 1099511628211ULL;
        }
    };
    for (const auto& f : lists)
        for (const auto& e : f.second)
            add(f.first + "\t" + e.first + "\t" + e.second + "\n");
    char b[24];
    snprintf(b, sizeof(b), "%016llx", (unsigned long long)h);
    return b;
}

string NodeLists::fingerprint() const {
    lock_guard<mutex> g(_mutex);
    return fingerprintOf(_lists);
}

string NodeLists::_stamp(const string& path) {
    struct stat st;
    if (stat(path.c_str(), &st) != 0)
        return "";
#ifdef __APPLE__
    const long nsec = st.st_mtimespec.tv_nsec;
#elif defined(_WIN32)
    // (Windows' stat has whole seconds)
    const long nsec = 0;
#else
    const long nsec = st.st_mtim.tv_nsec;
#endif
    return to_string((long long)st.st_mtime) + "." + to_string(nsec) + "/" + to_string((long long)st.st_size);
}

string NodeLists::getPath() const {
    lock_guard<mutex> g(_mutex);
    return _path;
}

bool NodeLists::load(const string& path, string& err) {
    lock_guard<mutex> g(_mutex);
    _path = path;
    return _loadLocked(err);
}

bool NodeLists::reloadIfChanged(string& err) {
    lock_guard<mutex> g(_mutex);
    if (_path.empty() || _stamp(_path) == _loadedStamp)
        return false;
    return _loadLocked(err);
}

bool NodeLists::_loadLocked(string& err) {
    _loadedStamp = _stamp(_path);
    ifstream f(_path);
    if (!f.is_open()) {
        if (access(_path.c_str(), F_OK) != 0) {
            _lists.clear();
            return true;
        }
        err = "can't read " + _path;
        return false;
    }
    map<string, map<string, string>> lists;
    try {
        json doc = json::parse(f);
        if (!doc.is_object()) {
            err = _path + " should be {\"allowlist\": {\"node\": \"reason\"}, \"denylist\": {...}}";
            return false;
        }
        for (auto& [family, entries] : doc.items()) {
            if (!validFamily(family) || !entries.is_object()) {
                err = _path + ": \"" + family + "\" isn't a list (allowlist, denylist, bridgeignore) of entry: reason";
                return false;
            }
            for (auto& [entry, reason] : entries.items()) {
                if (!validEntry(entry) || !reason.is_string()) {
                    err = _path + ": \"" + entry + "\" in " + family + " isn't a node number or call sign with a reason";
                    return false;
                }
                lists[family][entry] = reason.get<string>();
            }
        }
    } catch (json::exception& ex) {
        err = _path + " isn't valid: " + ex.what();
        return false;
    }
    _lists = lists;
    return true;
}

bool NodeLists::_save(string& err) {
    if (_path.empty())
        return true;
    json doc = json::object();
    for (const auto& f : _lists) {
        doc[f.first] = json::object();
        for (const auto& e : f.second)
            doc[f.first][e.first] = e.second;
    }
    const string tmp = _path + ".tmp";
    {
        ofstream f(tmp);
        if (!f.is_open()) {
            err = "can't write " + tmp + ": " + strerror(errno);
            return false;
        }
        f << doc.dump(2, ' ', false, nlohmann::json::error_handler_t::replace) << endl;
        if (!f.good()) {
            err = "can't write " + tmp;
            return false;
        }
    }
    if (rename(tmp.c_str(), _path.c_str()) != 0) {
        err = string("can't replace ") + _path + ": " + strerror(errno);
        return false;
    }
    _loadedStamp = _stamp(_path);
    return true;
}

    }
}
