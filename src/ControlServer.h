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
 * A local (Unix domain) socket that scripts can send one-line commands to. The
 * connection is one request, one reply: the client sends a line, the server 
 * writes the reply and closes (like "asterisk -rx"). See amp-rx and
 * NodeCommands.
 *
 * Everything runs on a thread of its own and only reads the state that is 
 * shared with the audio thread through the handler, so it can't hold anything up.
 */
class ControlServer {
public:

    using Handler = std::function<std::string(const std::string& line)>;

    /**
     * @param path Where the socket goes. A socket that is left over from an 
     *   earlier run is replaced (anything else at that path is left alone).
     * @param mode Permissions on the socket (ex: 0660).
     */
    ControlServer(Log& log, const std::string& path, unsigned mode, Handler handler);
    ~ControlServer();

    /**
     * @returns False (and err says why) if the socket can't be set up, for 
     * example when the directory isn't there. The program can still run without it.
     */
    bool start(std::string& err);

    void stop();

    const std::string& getPath() const { return _path; }

private:

    void _run();
    void _serve(int fd);

    Log& _log;
    const std::string _path;
    const unsigned _mode;
    const Handler _handler;
    int _listenFd = -1;
    std::thread _thread;
    std::atomic<bool> _running { false };
};

    }
}
