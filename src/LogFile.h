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

#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace kc1fsz {

class Log;

    namespace amp {

/**
 * A text file that lines are added to, for other programs to read. A thread of its own does 
 * the writing, so that the audio never waits for a disk. The file is opened for each write:
 * it can be moved away (logrotate), and a new one is started. Thread-safe.
 */
class LogFile {
public:

    /** @param header The first line of a new file (empty: none) */
    LogFile(Log& log, const std::string& path, const std::string& header = "");
    /** Writes what is left */
    ~LogFile();

    /** @param line Without the line end */
    void write(const std::string& line);
    const std::string& getPath() const { return _path; }

private:

    void _run();
    void _append(const std::vector<std::string>& lines);

    Log& _log;
    const std::string _path, _header;
    // (a problem is logged once, until it works again)
    bool _failed = false;
    bool _running = true;
    std::mutex _mutex;
    std::condition_variable _cv;
    std::vector<std::string> _lines;
    std::thread _thread;
};

    }
}
