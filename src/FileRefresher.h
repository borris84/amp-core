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

#include <atomic>
#include <functional>
#include <string>
#include <thread>

namespace kc1fsz {

class Log;

    namespace amp {

/**
 * A file that is fetched again now and then (on a thread of its own): AllStarLink's
 * list of nodes, the country file. The download replaces the file only if it
 * looks right, and then the file is read again. Until the first download works,
 * whatever file is already there is used. A download that fails is tried again
 * after firstRetrySec, then twice as long each time, up to retrySec; the log
 * says why (for one that isn't right: what it was, ex: a web page).
 */
class FileRefresher {
public:

    struct Config {
        std::string name;           // for the log ("Node list")
        std::string what;           // what the file is, for the log ("node list")
        std::string path;
        std::string url;            // empty: never fetched
        unsigned refreshSec = 24 * 3600;
        unsigned retrySec = 3600;   // the longest wait after a failure
        unsigned firstRetrySec = 60;
        unsigned firstDelaySec = 5;
        std::string userAgent = "ampersand";
        // Is a download what it should be? (ex: has a '|' in it)
        std::function<bool(const std::string&)> looksRight;
        // Reads the file (at the start, and after each download) and logs what it read
        std::function<bool(const std::string& path)> load;
    };

    FileRefresher(Log& log) : _log(log) { }
    ~FileRefresher() { stop(); }

    /** Reads the file if it is there, and starts fetching it (if there is a URL). */
    void start(const Config& config);
    void stop();

private:

    void _run();
    bool _fetch(std::string& err);
    // "text/html: <!DOCTYPE html><html>..." (what came instead)
    static std::string _describe(const std::string& contentType, const std::string& body);

    Log& _log;
    Config _config;
    std::atomic<bool> _running { false };
    std::thread _thread;
};

    }
}
