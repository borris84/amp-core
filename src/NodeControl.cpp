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
#include <cstdlib>
#include <cstring>

#include "kc1fsz-tools/Log.h"

#include "NodeControl.h"

using namespace std;

namespace kc1fsz {
    namespace amp {

NodeControl::NodeControl(Log& log, const string& nodeNumber, const StatsCounters& counters)
:   _log(log), _commands(nodeNumber, counters, time(nullptr)) {
}

NodeControl::~NodeControl() {
    stop();
}

bool NodeControl::startFromEnv(const string& defaultPath, const string& overridePath) {
    string path = defaultPath;
    if (!overridePath.empty())
        path = overridePath;
    else if (getenv("AMP_CONTROL_SOCKET") != 0 && getenv("AMP_CONTROL_SOCKET")[0] != 0)
        path = getenv("AMP_CONTROL_SOCKET");
    if (path == "OFF" || path == "off") {
        _log.info("Control socket is off");
        return false;
    }
    return start(path, modeFromEnv(_log));
}

unsigned NodeControl::modeFromEnv(Log& log) {
    unsigned mode = 0660;
    if (getenv("AMP_CONTROL_SOCKET_MODE") != 0 && getenv("AMP_CONTROL_SOCKET_MODE")[0] != 0) {
        char* end = nullptr;
        const unsigned long m = strtoul(getenv("AMP_CONTROL_SOCKET_MODE"), &end, 8);
        if (*end != 0 || m > 0777)
            log.error("AMP_CONTROL_SOCKET_MODE must be octal permissions, using 660");
        else
            mode = (unsigned)m;
    }
    return mode;
}

bool NodeControl::start(const string& path, unsigned mode) {
    stop();
    // (a socket that other users can write to doesn't change anything)
    _commands.setSquelchTrim(_trims, (mode & 0002) == 0);
    _commands.setEmphasis(_emphasis, (mode & 0002) == 0);
    _commands.setDenoise(_denoise, (mode & 0002) == 0);
    _commands.setPlayback(_playback, (mode & 0002) == 0);
    _commands.setActions(_actions, (mode & 0002) == 0);
    _commands.setLists(_lists, (mode & 0002) == 0);
    _server = make_unique<ControlServer>(_log, path, mode, 
        [this](const string& line) { return _dispatcher ? _dispatcher(line) : _commands.execute(line); });
    string err;
    if (!_server->start(err)) {
        // Not fatal: the node works, scripts just can't ask it questions
        _log.info("No control socket (%s), amp-rx won't work", err.c_str());
        _server.reset();
        return false;
    }
    _log.info("Control socket %s (amp-rx)", path.c_str());
    return true;
}

void NodeControl::stop() {
    if (_server) {
        _server->stop();
        _server.reset();
    }
}

    }
}
