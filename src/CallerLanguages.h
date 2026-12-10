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
#pragma once

#include <ctime>
#include <map>
#include <mutex>
#include <string>

namespace kc1fsz {

class Log;

    namespace amp {

class NodeDatabase;
class CallCountries;

/**
 * Which language to speak to a caller in, and with what accent, from their 
 * call sign. A JSON file (re-read when it is saved):
 *
 *   {
 *     "default": "en",
 *     "countries": { "F": "fr", "VK": "en [Australian accent]", "GM": "en [Scottish accent]" },
 *     "prefixes": { "VE2": "fr [Quebecois accent]" },
 *     "calls": { "N2DYI": "en" },
 *     "nodes": { "506320": "en" }
 *   }
 *
 * A setting is a language (ISO 639-1, ex: "fr"), then, if wanted, the tag that
 * goes in front of what is said to them ("[Australian accent]"). "countries" 
 * are by the country's name in the country file (cty.dat: "United States",
 * "Scotland", "Puerto Rico") or its main prefix there ("K", "GM", "KP4"). What decides, first to last:
 * the node, the call sign, the longest of "prefixes" that the call sign starts
 * with, its country, and "default". A node's call sign is from AllStarLink's 
 * list of nodes. Thread-safe.
 */
class CallerLanguages {
public:

    struct Result {
        std::string language;   // "fr"
        std::string tag;        // "[Australian accent]", or empty
        std::string call;       // the caller's call sign, if known
        std::string country;    // "France", if known
        std::string countryPrefix;  // "F"
        std::string why;        // "node", "call", "prefix VE2", "country", "default"
    };

    CallerLanguages(Log& log, const NodeDatabase* nodes, const CallCountries* countries) 
    :   _log(log), _nodes(nodes), _countries(countries) { }

    /** The table. Read now, and again whenever it changes. */
    bool setFile(const std::string& path);

    /**
     * @param caller A node number, or a call sign (an app user, or for testing).
     */
    Result find(const std::string& caller) const;

    /** "61057: N2DYI, United States (K): en, by its country" (for the control socket). */
    std::string describe(const std::string& caller) const { return describe(caller, find(caller)); }
    static std::string describe(const std::string& caller, const Result& r);

    /** Reads a table (public for tests). Errors are in err; the old table stays. */
    bool loadText(const std::string& text, std::string& err);

    /** "en [Australian accent]" -> "en", "[Australian accent]" (false if not a language) */
    static bool parseSetting(const std::string& s, std::string& language, std::string& tag);

private:

    struct Setting {
        std::string language, tag;
    };

    void _reloadIfChanged() const;
    static bool _lookup(const std::map<std::string, Setting>& m, const std::string& key, Result& r);

    Log& _log;
    const NodeDatabase* _nodes;
    const CallCountries* _countries;
    std::string _path;
    mutable std::mutex _mutex;
    mutable std::mutex _reloadMutex;
    mutable time_t _mtime = 0;
    mutable bool _haveTable = false;
    Setting _default { "en", "" };
    std::map<std::string, Setting> _byCountry, _byPrefix, _byCall, _byNode;
};

    }
}
