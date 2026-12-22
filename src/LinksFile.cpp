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
#include <fstream>

#include <nlohmann/json.hpp>

#include "LinksFile.h"

using namespace std;
using json = nlohmann::json;

namespace kc1fsz {
    namespace amp {

bool LinksFile::validNode(const string& node) {
    if (node.empty() || node.size() > 15)
        return false;
    for (char c : node)
        if (!isalnum((unsigned char)c) && c != '-' && c != '_')
            return false;
    return true;
}

string LinksFile::nodeOf(const string& target) {
    const size_t slash = target.rfind('/');
    if (slash == string::npos)
        return target;
    string n = target.substr(slash + 1);
    const size_t comma = n.find(',');
    if (comma != string::npos)
        n = n.substr(0, comma);
    return n;
}

vector<LinksFile::Link> LinksFile::all() const {
    lock_guard<mutex> g(_mutex);
    return _links;
}

bool LinksFile::find(const string& node, Link& link) const {
    lock_guard<mutex> g(_mutex);
    for (const auto& l : _links)
        if (l.node == node) {
            link = l;
            return true;
        }
    return false;
}

bool LinksFile::set(const Link& link, string& err) {
    if (!validNode(link.node)) {
        err = "\"" + link.node + "\" isn't a node number or call sign";
        return false;
    }
    lock_guard<mutex> g(_mutex);
    bool found = false;
    for (auto& l : _links)
        if (l.node == link.node) {
            l = link;
            found = true;
        }
    if (!found)
        _links.push_back(link);
    string saveErr;
    if (!_save(saveErr))
        err = "changed, but not saved: " + saveErr;
    return true;
}

bool LinksFile::remove(const string& node, string& err) {
    lock_guard<mutex> g(_mutex);
    const size_t before = _links.size();
    for (auto it = _links.begin(); it != _links.end(); )
        it = (it->node == node) ? _links.erase(it) : it + 1;
    if (_links.size() == before)
        return false;
    string saveErr;
    if (!_save(saveErr))
        err = "changed, but not saved: " + saveErr;
    return true;
}

string LinksFile::_stamp(const string& path) {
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

string LinksFile::getPath() const {
    lock_guard<mutex> g(_mutex);
    return _path;
}

bool LinksFile::load(const string& path, string& err) {
    lock_guard<mutex> g(_mutex);
    _path = path;
    return _loadLocked(err);
}

bool LinksFile::reload(string& err) {
    lock_guard<mutex> g(_mutex);
    if (_path.empty()) {
        err = "there is no file";
        return false;
    }
    return _loadLocked(err);
}

bool LinksFile::reloadIfChanged(string& err) {
    lock_guard<mutex> g(_mutex);
    if (_path.empty())
        return false;
    if (_stamp(_path) == _loadedStamp)
        return false;
    return _loadLocked(err);
}

bool LinksFile::_loadLocked(string& err) {
    _loadedStamp = _stamp(_path);
    ifstream f(_path);
    if (!f.is_open()) {
        if (access(_path.c_str(), F_OK) != 0) {
            _links.clear();
            return true;
        }
        err = "can't read " + _path;
        return false;
    }
    vector<Link> links;
    try {
        json doc = json::parse(f);
        if (!doc.is_object() || !doc.contains("links") || !doc["links"].is_array()) {
            err = _path + " should be {\"links\": [{\"node\": \"...\", \"mode\": \"T\"}]}";
            return false;
        }
        for (const auto& j : doc["links"]) {
            Link l;
            if (!j.is_object() || !j.contains("node") || !j["node"].is_string() ||
                !validNode(j["node"].get<string>())) {
                err = _path + ": each link needs a \"node\" (a node number or call sign)";
                return false;
            }
            l.node = j["node"].get<string>();
            if (j.contains("mode")) {
                const string m = j["mode"].is_string() ? j["mode"].get<string>() : "";
                if (m != "T" && m != "R") {
                    err = _path + ": the mode of " + l.node + " is T (transceive) or R (monitor)";
                    return false;
                }
                l.mode = m[0];
            }
            if (j.contains("trunk")) {
                if (!j["trunk"].is_boolean()) {
                    err = _path + ": \"trunk\" of " + l.node + " is true or false";
                    return false;
                }
                l.trunk = j["trunk"].get<bool>();
            }
            if (j.contains("target")) {
                if (!j["target"].is_string()) {
                    err = _path + ": \"target\" of " + l.node + " is a string";
                    return false;
                }
                l.target = j["target"].get<string>();
            }
            for (const auto& o : links)
                if (o.node == l.node) {
                    err = _path + ": " + l.node + " is in it twice";
                    return false;
                }
            links.push_back(l);
        }
    } catch (json::exception& ex) {
        err = _path + " isn't valid: " + ex.what();
        return false;
    }
    _links = links;
    return true;
}

bool LinksFile::_save(string& err) {
    if (_path.empty())
        return true;
    json doc;
    doc["links"] = json::array();
    for (const auto& l : _links) {
        json j;
        j["node"] = l.node;
        j["mode"] = string(1, l.mode);
        j["trunk"] = l.trunk;
        if (!l.target.empty())
            j["target"] = l.target;
        doc["links"].push_back(j);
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
