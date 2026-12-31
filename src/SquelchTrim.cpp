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
#include <algorithm>
#include <stdio.h>
#include <sys/stat.h>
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
    if (_flags && ms > 1)
        ms = 1;
    if (!_words.empty() && ms > _words.size()) {
        err = "there is no such choice";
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

string SquelchTrim::_stamp(const string& path) {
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

string SquelchTrim::getPath() const {
    lock_guard<mutex> g(_mutex);
    return _path;
}

bool SquelchTrim::load(const string& path, string& err) {
    lock_guard<mutex> g(_mutex);
    _path = path;
    return _loadLocked(err);
}

bool SquelchTrim::reload(string& err) {
    lock_guard<mutex> g(_mutex);
    if (_path.empty()) {
        err = "there is no file";
        return false;
    }
    return _loadLocked(err);
}

bool SquelchTrim::reloadIfChanged(string& err) {
    lock_guard<mutex> g(_mutex);
    if (_path.empty())
        return false;
    if (_stamp(_path) == _loadedStamp)
        return false;
    return _loadLocked(err);
}

// What is in the file replaces the table only if all of it is good
bool SquelchTrim::_loadLocked(string& err) {
    // (what is read is what this is the stamp of, even if it turns out to be no good)
    _loadedStamp = _stamp(_path);
    ifstream f(_path);
    if (!f.is_open()) {
        // Not there yet is fine
        if (access(_path.c_str(), F_OK) != 0) {
            _trims.clear();
            return true;
        }
        err = "can't read " + _path;
        return false;
    }
    map<string, unsigned> trims;
    try {
        json doc = json::parse(f);
        if (!doc.is_object() || !doc.contains(_key) || !doc[_key].is_object()) {
            err = _path + " should be {\"" + _key + "\": {\"node\": " + (_flags ? "true" : _words.empty() ? "ms" : "\"" + _words[0] + "\"") + "}}";
            return false;
        }
        for (auto it = doc[_key].begin(); it != doc[_key].end(); ++it) {
            if (_flags) {
                if (!validNode(it.key()) || !it.value().is_boolean()) {
                    err = _path + ": \"" + it.key() + "\" isn't right (true or false)";
                    return false;
                }
                if (it.value().get<bool>())
                    trims[it.key()] = 1;
                continue;
            }
            if (!_words.empty()) {
                const string word = it.value().is_string() ? it.value().get<string>() : "";
                const auto w = find(_words.begin(), _words.end(), word);
                if (!validNode(it.key()) || (w == _words.end() && word != "off")) {
                    err = _path + ": \"" + it.key() + "\" isn't right (";
                    for (const auto& x : _words)
                        err += "\"" + x + "\", ";
                    err += "or \"off\")";
                    return false;
                }
                if (w != _words.end())
                    trims[it.key()] = (unsigned)(w - _words.begin()) + 1;
                continue;
            }
            if (!validNode(it.key()) || !it.value().is_number_integer() || it.value().get<int>() < 0 || 
                it.value().get<int>() > (int)MAX_MS) {
                err = _path + ": the trim of \"" + it.key() + "\" isn't right (0 to " + to_string(MAX_MS) + " ms)";
                return false;
            }
            if (it.value().get<int>() > 0)
                trims[it.key()] = it.value().get<unsigned>();
        }
    } catch (json::exception& ex) {
        err = _path + " isn't valid: " + ex.what();
        return false;
    }
    _trims = trims;
    return true;
}

// Written to a new file that then replaces the old one, so that a crash in the middle
// can't leave half of one
bool SquelchTrim::_save(string& err) {
    if (_path.empty())
        return true;
    json doc;
    doc[_key] = json::object();
    for (const auto& t : _trims) {
        if (_flags)
            doc[_key][t.first] = true;
        else if (!_words.empty())
            doc[_key][t.first] = _words.at(t.second - 1);
        else
            doc[_key][t.first] = t.second;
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
    // This is our own change, so it isn't one to read again
    _loadedStamp = _stamp(_path);
    return true;
}

    }
}
