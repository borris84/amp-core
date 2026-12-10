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
#include <cctype>
#include <fstream>
#include <sstream>
#include <sys/stat.h>

#include <nlohmann/json.hpp>

#include "kc1fsz-tools/Log.h"

#include "CallCountries.h"
#include "NodeDatabase.h"
#include "CallerLanguages.h"

using namespace std;

namespace kc1fsz {
    namespace amp {

static bool isNodeNumber(const string& s) {
    if (s.empty())
        return false;
    for (char c : s)
        if (!isdigit((unsigned char)c))
            return false;
    return true;
}

static string upper(const string& s) {
    string r;
    for (char c : s)
        r += (char)toupper((unsigned char)c);
    return r;
}

// A call sign as it's shown: upper case, without spaces or '*' around it
static string cleanCall(const string& s) {
    size_t a = 0, b = s.size();
    while (a < b && (isspace((unsigned char)s[a]) || s[a] == '*')) a++;
    while (b > a && (isspace((unsigned char)s[b - 1]) || s[b - 1] == '*')) b--;
    return upper(s.substr(a, b - a));
}

bool CallerLanguages::parseSetting(const string& s, string& language, string& tag) {
    size_t i = 0;
    while (i < s.size() && isspace((unsigned char)s[i])) i++;
    language.clear();
    while (i < s.size() && !isspace((unsigned char)s[i]))
        language += (char)tolower((unsigned char)s[i++]);
    while (i < s.size() && isspace((unsigned char)s[i])) i++;
    tag = s.substr(i);
    while (!tag.empty() && isspace((unsigned char)tag.back()))
        tag.pop_back();
    if (language.size() < 2 || language.size() > 3)
        return false;
    for (char c : language)
        if (c < 'a' || c > 'z')
            return false;
    return true;
}

bool CallerLanguages::loadText(const string& text, string& err) {
    nlohmann::json j;
    try {
        j = nlohmann::json::parse(text);
    } catch (const exception& e) {
        err = e.what();
        return false;
    }
    if (!j.is_object()) {
        err = "not a JSON object";
        return false;
    }
    Setting def { "en", "" };
    map<string, Setting> byCountry, byPrefix, byCall, byNode;
    auto setting = [&](const string& where, const nlohmann::json& v, Setting& s) {
        if (!v.is_string()) {
            err = where + " isn't a string";
            return false;
        }
        if (!parseSetting(v.get<string>(), s.language, s.tag)) {
            err = where + ": \"" + v.get<string>() + "\" doesn't start with a language (ex: \"fr\")";
            return false;
        }
        return true;
    };
    for (auto it = j.begin(); it != j.end(); ++it) {
        const string& k = it.key();
        if (k == "default") {
            if (!setting("default", it.value(), def))
                return false;
            continue;
        }
        map<string, Setting>* m = nullptr;
        if (k == "countries") m = &byCountry;
        else if (k == "prefixes") m = &byPrefix;
        else if (k == "calls") m = &byCall;
        else if (k == "nodes") m = &byNode;
        // (anything else is ignored, ex: "_comment")
        if (!m)
            continue;
        if (!it.value().is_object()) {
            err = k + " isn't a JSON object";
            return false;
        }
        for (auto e = it.value().begin(); e != it.value().end(); ++e) {
            Setting s;
            if (!setting(k + " " + e.key(), e.value(), s))
                return false;
            (*m)[k == "nodes" ? e.key() : upper(e.key())] = s;
        }
    }
    lock_guard<mutex> g(_mutex);
    _default = def;
    _byCountry.swap(byCountry);
    _byPrefix.swap(byPrefix);
    _byCall.swap(byCall);
    _byNode.swap(byNode);
    _haveTable = true;
    return true;
}

bool CallerLanguages::setFile(const string& path) {
    _path = path;
    _mtime = 0;
    _reloadIfChanged();
    return _haveTable;
}

void CallerLanguages::_reloadIfChanged() const {
    if (_path.empty())
        return;
    lock_guard<mutex> rg(_reloadMutex);
    struct stat st;
    if (stat(_path.c_str(), &st) != 0) {
        if (_mtime != (time_t)-1)
            _log.error("Caller languages: can't read %s", _path.c_str());
        _mtime = (time_t)-1;
        return;
    }
    if (st.st_mtime == _mtime)
        return;
    _mtime = st.st_mtime;
    ifstream f(_path, ios::binary);
    stringstream ss;
    ss << f.rdbuf();
    string err;
    // (loadText isn't const: the table is what changes)
    if (const_cast<CallerLanguages*>(this)->loadText(ss.str(), err)) {
        lock_guard<mutex> g(_mutex);
        _log.info("Caller languages: %u countries, %u prefixes, %u calls, %u nodes from %s",
            (unsigned)_byCountry.size(), (unsigned)_byPrefix.size(), (unsigned)_byCall.size(), 
            (unsigned)_byNode.size(), _path.c_str());
    } else
        _log.error("Caller languages: %s: %s (%s)", _path.c_str(), err.c_str(),
            _haveTable ? "the last good one is used" : "English is used");
}

bool CallerLanguages::_lookup(const map<string, Setting>& m, const string& key, Result& r) {
    auto it = m.find(key);
    if (it == m.end())
        return false;
    r.language = it->second.language;
    r.tag = it->second.tag;
    return true;
}

CallerLanguages::Result CallerLanguages::find(const string& caller) const {
    _reloadIfChanged();
    Result r;
    // Who it is (outside the lock: the other lists have their own)
    string node;
    if (isNodeNumber(caller)) {
        node = caller;
        NodeDatabase::Info info;
        if (_nodes && _nodes->find(caller, info))
            r.call = cleanCall(info.call);
    } else
        r.call = cleanCall(caller);
    const string prefixPart = CallCountries::prefixPart(r.call);
    CallCountries::Country country;
    if (!r.call.empty() && _countries && _countries->find(r.call, country)) {
        r.country = country.name;
        r.countryPrefix = country.prefix;
    }

    lock_guard<mutex> g(_mutex);
    if (!node.empty() && _lookup(_byNode, node, r)) {
        r.why = "node";
        return r;
    }
    if (!r.call.empty()) {
        // As it is, or without /P...
        string base;
        for (char c : r.call) {
            if (c == '/' || c == '-' || c == ' ')
                break;
            base += c;
        }
        if (_lookup(_byCall, r.call, r) || _lookup(_byCall, base, r) || 
            (!prefixPart.empty() && _lookup(_byCall, prefixPart, r))) {
            r.why = "call";
            return r;
        }
        for (size_t len = prefixPart.size(); len > 0; len--) {
            if (_lookup(_byPrefix, prefixPart.substr(0, len), r)) {
                r.why = "prefix " + prefixPart.substr(0, len);
                return r;
            }
        }
        if (!r.countryPrefix.empty() && (_lookup(_byCountry, upper(r.countryPrefix), r) ||
            _lookup(_byCountry, upper(r.country), r))) {
            r.why = "country";
            return r;
        }
    }
    r.language = _default.language;
    r.tag = _default.tag;
    r.why = "default";
    return r;
}

string CallerLanguages::describe(const string& caller, const Result& r) {
    string s = caller + ": ";
    if (r.call.empty())
        s += "no call sign";
    else if (r.call != upper(caller))
        s += r.call;
    if (!r.country.empty())
        s += string(s.back() == ' ' ? "" : ", ") + r.country + " (" + r.countryPrefix + ")";
    else if (!r.call.empty())
        s += string(s.back() == ' ' ? "" : ", ") + "country not known";
    s += ": " + r.language;
    if (!r.tag.empty())
        s += " " + r.tag;
    s += ", by " + string(r.why == "country" ? "its country" : r.why == "default" ? "default" : r.why);
    return s;
}

    }
}
