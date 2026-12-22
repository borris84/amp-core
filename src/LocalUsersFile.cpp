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
#include <sys/stat.h>

#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>

#include "LocalUsersFile.h"

using namespace std;

namespace kc1fsz {

    namespace amp {

static string trim(const string& s) {
    size_t a = 0, b = s.size();
    while (a < b && isspace((unsigned char)s[a])) a++;
    while (b > a && isspace((unsigned char)s[b - 1])) b--;
    return s.substr(a, b - a);
}

static string lower(string s) {
    for (auto& c : s) c = (char)tolower((unsigned char)c);
    return s;
}

static string upper(string s) {
    for (auto& c : s) c = (char)toupper((unsigned char)c);
    return s;
}

// "a, b c" -> { a, b, c }
static vector<string> listOf(const string& v, bool caps) {
    vector<string> out;
    string item;
    for (char c : v + ",") {
        if (c == ',' || isspace((unsigned char)c)) {
            if (!item.empty())
                out.push_back(caps ? upper(item) : item);
            item.clear();
        } else
            item += c;
    }
    return out;
}

static bool goodName(const string& n) {
    if (n.empty() || n.size() > 32)
        return false;
    for (char c : n)
        if (!isalnum((unsigned char)c) && c != '.' && c != '_' && c != '-')
            return false;
    return true;
}

void LocalUsersFile::parse(const string& text, const vector<string>& reserved,
    map<string, LocalIAXUser>& users, vector<string>& errors) {

    users.clear();
    istringstream in(text);
    string line, section;
    unsigned lineNo = 0;
    // The sections, and the ones that are set aside (a problem with them)
    map<string, LocalIAXUser> found;
    vector<string> order, bad;
    auto err = [&errors, &lineNo](const string& what) {
        errors.push_back("line " + to_string(lineNo) + ": " + what);
    };

    while (getline(in, line)) {
        lineNo++;
        line = trim(line);
        if (line.empty() || line[0] == ';' || line[0] == '#')
            continue;
        if (line[0] == '[') {
            const size_t e = line.find(']');
            const string name = e == string::npos ? "" : trim(line.substr(1, e - 1));
            section = "";
            if (!goodName(name)) {
                err("\"" + line + "\" isn't a user name (letters, digits, . _ -, up to 32)");
                continue;
            }
            if (std::find(reserved.begin(), reserved.end(), name) != reserved.end()) {
                err(name + " can't be a user: the hub uses that name");
                continue;
            }
            if (found.count(name)) {
                err(name + " is there twice: the second is left out");
                bad.push_back(name);
                continue;
            }
            section = name;
            found[name] = LocalIAXUser();
            order.push_back(name);
            continue;
        }
        const size_t eq = line.find('=');
        if (eq == string::npos) {
            err("\"" + line + "\" isn't a setting (name = value)");
            continue;
        }
        if (section.empty())
            continue;
        const string key = lower(trim(line.substr(0, eq)));
        string value = trim(line.substr(eq + 1));
        // A comment after a value (" ; ..."), but not in a secret: all of it is
        // the secret
        if (key != "secret") {
            for (size_t i = 1; i < value.size(); i++)
                if ((value[i] == ';' || value[i] == '#') && isspace((unsigned char)value[i - 1])) {
                    value = trim(value.substr(0, i));
                    break;
                }
        }
        LocalIAXUser& u = found[section];
        if (key == "secret")
            u.secret = value;
        else if (key == "callsign") {
            const string v = upper(value);
            u.callsign = (v == "CALLERID" || v.empty()) ? "" : v;
        }
        else if (key == "callsigns")
            u.callsigns = listOf(value, true);
        else if (key == "nodes")
            u.nodes = listOf(value, false);
        else if (key == "calltoken") {
            const string v = lower(value);
            if (v == "yes" || v == "on" || v == "true")
                u.callToken = true;
            else if (v == "no" || v == "off" || v == "false")
                u.callToken = false;
            else
                err("calltoken is yes or no");
        }
        else
            err("\"" + key + "\" isn't a setting (secret, callsign, callsigns, nodes, calltoken)");
    }

    for (const string& name : order) {
        const LocalIAXUser& u = found[name];
        if (u.secret.empty()) {
            errors.push_back(name + " has no secret: left out");
            continue;
        }
        users[name] = u;
    }
}

LocalUsersFile::LocalUsersFile(Log& log, const string& path, const vector<string>& reserved)
:   _log(log),
    _path(path),
    _reserved(reserved) {
}

bool LocalUsersFile::any() {
    check();
    return !_users.empty();
}

bool LocalUsersFile::find(const char* name, LocalIAXUser& user) {
    check();
    auto it = _users.find(name);
    if (it == _users.end())
        return false;
    user = it->second;
    return true;
}

void LocalUsersFile::check() {

    const time_t now = time(0);
    if (_lastCheck != 0 && now - _lastCheck < 2)
        return;
    _lastCheck = now;

    struct stat st;
    if (stat(_path.c_str(), &st) != 0) {
        if (_seen || _mtimeNs == -1) {
            if (_seen)
                _log.info("Local IAX users: %s is gone, so there are none", _path.c_str());
            _users.clear();
            _seen = false;
            _mtimeNs = -2;
        }
        return;
    }
#ifdef __APPLE__
    const long long mtimeNs = (long long)st.st_mtimespec.tv_sec * 1000000000LL + st.st_mtimespec.tv_nsec;
#else
    const long long mtimeNs = (long long)st.st_mtim.tv_sec * 1000000000LL + st.st_mtim.tv_nsec;
#endif
    if (_seen && mtimeNs == _mtimeNs && (long long)st.st_size == _size && 
        (long long)st.st_ino == _inode)
        return;

    ifstream f(_path);
    if (!f) {
        _log.error("Local IAX users: %s can't be read (it should belong to the hub's group: "
            "chown root:amp-hub, chmod 640)", _path.c_str());
        _seen = true;
        _mtimeNs = mtimeNs; _size = st.st_size; _inode = st.st_ino;
        _users.clear();
        return;
    }
    stringstream text;
    text << f.rdbuf();

    vector<string> errors;
    parse(text.str(), _reserved, _users, errors);
    for (const string& e : errors)
        _log.error("Local IAX users, %s %s", _path.c_str(), e.c_str());
    string names;
    for (const auto& u : _users) {
        names += (names.empty() ? "" : ", ") + u.first;
        if (u.second.secret.size() < 12)
            _log.info("Local IAX user %s: a secret this short is easy to guess", u.first.c_str());
    }
    _log.info("Local IAX users: %u from %s%s%s", (unsigned)_users.size(), _path.c_str(),
        names.empty() ? "" : ": ", names.c_str());
    if (st.st_mode & S_IROTH)
        _log.info("Local IAX users: anyone on this machine can read %s (chmod 640)", _path.c_str());

    _seen = true;
    _mtimeNs = mtimeNs; _size = st.st_size; _inode = st.st_ino;
}

    }
}
