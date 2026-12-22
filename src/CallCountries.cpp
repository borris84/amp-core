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
#include <cctype>
#include <fstream>
#include <sstream>
#include <vector>

#include "kc1fsz-tools/Log.h"

#include "CallCountries.h"

using namespace std;

namespace kc1fsz {
    namespace amp {

void CallCountries::start(const string& path, const string& url) {
    FileRefresher::Config c;
    c.name = "Country file";
    c.what = "country file";
    c.path = path;
    c.url = url;
    // (it's updated about once a month)
    c.refreshSec = 7 * 24 * 3600;
    c.retrySec = 6 * 3600;
    c.looksRight = [](const string& body) { 
        return body.find("United States:") != string::npos && body.find(';') != string::npos; 
    };
    c.load = [this](const string& p) {
        if (!loadFile(p))
            return false;
        lock_guard<mutex> g(_mutex);
        _log.info("Country file: %u countries, %u prefixes from %s", (unsigned)_countries, 
            (unsigned)_prefixes.size(), p.c_str());
        return true;
    };
    _refresher.start(c);
}

bool CallCountries::loadFile(const string& path) {
    ifstream f(path, ios::binary);
    if (!f.is_open())
        return false;
    stringstream ss;
    ss << f.rdbuf();
    return loadText(ss.str());
}

static string trim(const string& s) {
    size_t a = 0, b = s.size();
    while (a < b && isspace((unsigned char)s[a])) a++;
    while (b > a && isspace((unsigned char)s[b - 1])) b--;
    return s.substr(a, b - a);
}

// A prefix or call in the list without its zone, place and time overrides:
// "VE2[4]" -> "VE2", "=AA0BY(3)[6]" -> "=AA0BY"
static string stripOverrides(const string& s) {
    string r;
    char close = 0;
    for (char c : s) {
        if (close) {
            if (c == close)
                close = 0;
            continue;
        }
        switch (c) {
            case '(': close = ')'; break;
            case '[': close = ']'; break;
            case '<': close = '>'; break;
            case '{': close = '}'; break;
            case '~': close = '~'; break;
            default:
                if (!isspace((unsigned char)c))
                    r += (char)toupper((unsigned char)c);
        }
    }
    return r;
}

// A country is a line "Name: CQ: ITU: continent: lat: lon: tz: prefix:", then
// its prefixes and calls ("=CALL"), separated by commas, ending in ';'
bool CallCountries::loadText(const string& text) {
    map<string, Country> prefixes, calls;
    size_t countries = 0;
    size_t pos = 0;
    while (pos < text.size()) {
        const size_t semi = text.find(';', pos);
        if (semi == string::npos)
            break;
        // (from the start of the country's name)
        size_t start = pos;
        while (start < semi && isspace((unsigned char)text[start]))
            start++;
        const string rec = text.substr(start, semi - start);
        pos = semi + 1;
        // The header is the first line
        const size_t nl = rec.find('\n');
        if (nl == string::npos)
            continue;
        vector<string> fields;
        {
            string cur;
            for (char c : rec.substr(0, nl)) {
                if (c == ':') { fields.push_back(trim(cur)); cur.clear(); }
                else cur += c;
            }
        }
        if (fields.size() < 8 || fields[0].empty() || fields[7].empty())
            continue;
        Country country;
        country.name = fields[0];
        country.prefix = fields[7];
        // (a '*': a country only for the WAE award, like Sicily)
        if (country.prefix[0] == '*')
            country.prefix = country.prefix.substr(1);
        countries++;
        string cur;
        auto add = [&]() {
            const string p = stripOverrides(cur);
            cur.clear();
            if (p.empty())
                return;
            if (p[0] == '=') {
                if (p.size() > 1)
                    calls[p.substr(1)] = country;
            } else
                prefixes[p] = country;
        };
        for (char c : rec.substr(nl + 1)) {
            if (c == ',') add();
            else cur += c;
        }
        add();
    }
    if (countries == 0)
        return false;
    lock_guard<mutex> g(_mutex);
    _prefixes.swap(prefixes);
    _calls.swap(calls);
    _countries = countries;
    return true;
}

size_t CallCountries::size() const {
    lock_guard<mutex> g(_mutex);
    return _countries;
}

static bool hasDigit(const string& s) {
    for (char c : s)
        if (isdigit((unsigned char)c))
            return true;
    return false;
}

static bool hasLetter(const string& s) {
    for (char c : s)
        if (isalpha((unsigned char)c))
            return true;
    return false;
}

// Upper case, without what can be around it in AllStarLink's list (" E25LG",
// "*NH2Y*"), and nothing after a space, '-' or '_' ("N2DYI-L", "W1AW club", "AE7BF_HUB")
static string normalize(const string& call) {
    size_t i = 0;
    while (i < call.size() && (isspace((unsigned char)call[i]) || call[i] == '*'))
        i++;
    string r;
    for (; i < call.size(); i++) {
        const char c = call[i];
        if (isspace((unsigned char)c) || c == '-' || c == '*' || c == '_')
            break;
        r += (char)toupper((unsigned char)c);
    }
    return r;
}

string CallCountries::prefixPart(const string& call) {
    const string n = normalize(call);
    vector<string> parts;
    {
        string cur;
        for (char c : n) {
            if (c == '/') { parts.push_back(cur); cur.clear(); }
            else cur += c;
        }
        parts.push_back(cur);
    }
    // What doesn't change the country: /P, /M, /MM, /QRP... and a call area 
    // digit (N2DYI/4)
    vector<string> keep;
    for (const auto& p : parts) {
        if (p.empty() || p == "P" || p == "M" || p == "MM" || p == "AM" || p == "A" || 
            p == "QRP" || p == "QRPP" || p == "R" || p == "B" || p == "LH" || p == "J" ||
            p == "E" || p == "AE" || p == "AG" || p == "KT" || p == "N")
            continue;
        if (p.size() == 1 && isdigit((unsigned char)p[0]))
            continue;
        keep.push_back(p);
    }
    if (keep.empty())
        return "";
    // F/N2DYI, N2DYI/KH6: the shorter is where it's being used from 
    string r = keep[0];
    for (size_t i = 1; i < keep.size(); i++)
        if (keep[i].size() < r.size())
            r = keep[i];
    // A call sign has a letter and a digit in it (a prefix like "F" doesn't 
    // need the digit, when it goes with a call: F/N2DYI)
    for (char c : r)
        if (!isalnum((unsigned char)c))
            return "";
    if (!hasLetter(r) || (keep.size() == 1 && !hasDigit(r)))
        return "";
    return r;
}

bool CallCountries::find(const string& call, Country& country) const {
    const string n = normalize(call);
    if (n.empty())
        return false;
    lock_guard<mutex> g(_mutex);
    // A call that has its own entry, as it is or without /P...
    auto c = _calls.find(n);
    if (c != _calls.end()) {
        country = c->second;
        return true;
    }
    const string p = prefixPart(n);
    if (p.empty())
        return false;
    c = _calls.find(p);
    if (c != _calls.end()) {
        country = c->second;
        return true;
    }
    // ... otherwise its longest prefix
    for (size_t len = p.size(); len > 0; len--) {
        auto it = _prefixes.find(p.substr(0, len));
        if (it != _prefixes.end()) {
            country = it->second;
            return true;
        }
    }
    return false;
}

    }
}
