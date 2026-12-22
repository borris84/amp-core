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
#pragma once

#include <map>
#include <mutex>
#include <string>

#include "FileRefresher.h"

namespace kc1fsz {

class Log;

    namespace amp {

/**
 * Which country (DXCC entity) a call sign is from, from AD1C's country file
 * (cty.dat, https://www.country-files.com/), the one that contest loggers use. 
 * It knows the prefixes (W, K, N, AA-AL are the US; KP4 is Puerto Rico; 2E, G 
 * and M are England; GM, MM and 2M are Scotland...) and the call signs that 
 * don't go by their prefix. Fetched again once a week (on a thread of its own). 
 * Thread-safe.
 */
class CallCountries {
public:

    struct Country {
        std::string name;       // "Scotland"
        std::string prefix;     // its main prefix, as in the file: "GM" ("GM/s" for Shetland)
    };

    CallCountries(Log& log) : _log(log), _refresher(log) { }
    ~CallCountries() { stop(); }

    /**
     * @param path Where the file is kept (read now if it is there).
     * @param url Where it is fetched from (empty: never fetched).
     */
    void start(const std::string& path, const std::string& url);
    void stop() { _refresher.stop(); }

    /**
     * The country of a call sign. Portable calls are understood: F/N2DYI is
     * France, N2DYI/KH6 Hawaii, N2DYI/P and N2DYI/4 the US. 
     */
    bool find(const std::string& call, Country& country) const;

    size_t size() const;

    /** Reads a file in that format (public for tests). */
    bool loadFile(const std::string& path);
    bool loadText(const std::string& text);

    /** 
     * The part of a call sign that says where it is from: "F" for F/N2DYI,
     * "N2DYI" for N2DYI/P (public for tests). Upper case, without anything 
     * after a space or a '-'. Empty if it isn't a call sign.
     */
    static std::string prefixPart(const std::string& call);

private:

    Log& _log;
    mutable std::mutex _mutex;
    // The countries; the prefixes and the full calls, each to its country
    std::map<std::string, Country> _prefixes, _calls;
    size_t _countries = 0;
    FileRefresher _refresher;
};

    }
}
