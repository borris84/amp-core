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
#include <cerrno>
#include <cstring>
#include <filesystem>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include "kc1fsz-tools/Log.h"

#include "LogFile.h"

using namespace std;

namespace kc1fsz {
    namespace amp {

// Lines that wait for a disk that doesn't answer
#define MAX_WAITING (10000)

LogFile::LogFile(Log& log, const string& path, const string& header) 
:   _log(log), _path(path), _header(header) {
    error_code ec;
    filesystem::create_directories(filesystem::path(path).parent_path(), ec);
    // (made now, so that a wrong path is seen at startup)
    _append({ });
    _thread = thread(&LogFile::_run, this);
}

LogFile::~LogFile() {
    {
        lock_guard<mutex> l(_mutex);
        _running = false;
    }
    _cv.notify_all();
    _thread.join();
}

void LogFile::write(const string& line) {
    {
        lock_guard<mutex> l(_mutex);
        if (_lines.size() >= MAX_WAITING)
            return;
        _lines.push_back(line);
    }
    _cv.notify_all();
}

void LogFile::_run() {
    while (true) {
        vector<string> lines;
        {
            unique_lock<mutex> l(_mutex);
            _cv.wait(l, [this]() { return !_lines.empty() || !_running; });
            if (_lines.empty())
                return;
            lines.swap(_lines);
        }
        _append(lines);
    }
}

void LogFile::_append(const vector<string>& lines) {
    const int fd = open(_path.c_str(), O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC, 0644);
    string text;
    struct stat st;
    if (fd >= 0 && !_header.empty() && fstat(fd, &st) == 0 && st.st_size == 0)
        text = _header + "\n";
    for (const string& s : lines)
        text += s + "\n";
    bool ok = fd >= 0;
    for (size_t at = 0; ok && at < text.size(); ) {
        const ssize_t n = ::write(fd, text.data() + at, text.size() - at);
        if (n > 0)
            at += (size_t)n;
        else if (n < 0 && errno != EINTR)
            ok = false;
    }
    if (!ok && !_failed)
        _log.error("Can't write to %s: %s", _path.c_str(), strerror(errno));
    else if (ok && _failed)
        _log.info("Writing to %s again", _path.c_str());
    _failed = !ok;
    if (fd >= 0)
        close(fd);
}

    }
}
