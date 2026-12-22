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
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include "kc1fsz-tools/Log.h"

#include "ControlServer.h"

using namespace std;

namespace kc1fsz {
    namespace amp {

// A command is a short line
static const unsigned MAX_REQUEST = 1024;

// When the program is stopped with a signal the destructors don't run, so 
// the socket file is removed here. Only the sockets that this handler was set 
// up for are removed (a program has one).
static char signalCleanupPath[sizeof(((struct sockaddr_un*)0)->sun_path)] = { 0 };

static void cleanupOnSignal(int sig) {
    if (signalCleanupPath[0])
        unlink(signalCleanupPath);
    signal(sig, SIG_DFL);
    raise(sig);
}

ControlServer::ControlServer(Log& log, const string& path, unsigned mode, Handler handler)
:   _log(log), _path(path), _mode(mode), _handler(handler) {
}

ControlServer::~ControlServer() {
    stop();
}

bool ControlServer::start(string& err) {

    if (_running)
        return true;

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    if (_path.empty() || _path.length() >= sizeof(addr.sun_path)) {
        err = "socket path is empty or too long";
        return false;
    }
    strcpy(addr.sun_path, _path.c_str());

    // A leftover socket from an earlier run is in the way, but never remove
    // anything else
    struct stat st;
    if (lstat(_path.c_str(), &st) == 0) {
        if (!S_ISSOCK(st.st_mode)) {
            err = _path + " exists and is not a socket";
            return false;
        }
        unlink(_path.c_str());
    }

    _listenFd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (_listenFd < 0) {
        err = strerror(errno);
        return false;
    }
    // A client that goes away must not kill us
    signal(SIGPIPE, SIG_IGN);

    // Create it with the right permissions from the start
    const mode_t oldMask = umask(~_mode & 0777);
    const int rc = ::bind(_listenFd, (struct sockaddr*)&addr, sizeof(addr));
    const int bindErrno = errno;
    umask(oldMask);
    if (rc < 0) {
        err = string(strerror(bindErrno)) + " (" + _path + ")";
        close(_listenFd);
        _listenFd = -1;
        return false;
    }
    chmod(_path.c_str(), _mode);
    // Remove the socket on SIGTERM/SIGINT, unless the program has its own 
    // handling of those
    strcpy(signalCleanupPath, _path.c_str());
    for (int sig : { SIGTERM, SIGINT }) {
        struct sigaction cur;
        if (sigaction(sig, nullptr, &cur) == 0 && cur.sa_handler == SIG_DFL)
            signal(sig, cleanupOnSignal);
    }
    if (listen(_listenFd, 8) < 0) {
        err = strerror(errno);
        close(_listenFd);
        _listenFd = -1;
        unlink(_path.c_str());
        return false;
    }

    _running = true;
    _thread = thread([this]() { _run(); });
    return true;
}

void ControlServer::stop() {
    if (!_running)
        return;
    _running = false;
    if (_thread.joinable())
        _thread.join();
    if (_listenFd >= 0) {
        close(_listenFd);
        _listenFd = -1;
        unlink(_path.c_str());
        signalCleanupPath[0] = 0;
    }
}

void ControlServer::_run() {
    while (_running) {
        struct pollfd p = { _listenFd, POLLIN, 0 };
        if (poll(&p, 1, 250) <= 0)
            continue;
        const int fd = accept(_listenFd, nullptr, nullptr);
        if (fd < 0)
            continue;
        _serve(fd);
        close(fd);
    }
}

void ControlServer::_serve(int fd) {

    // A client that doesn't say anything is dropped
    struct timeval tv = { 2, 0 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    string line;
    char buf[256];
    while (line.length() < MAX_REQUEST && line.find('\n') == string::npos) {
        const ssize_t n = read(fd, buf, sizeof(buf));
        if (n <= 0)
            break;
        line.append(buf, n);
    }
    const size_t eol = line.find('\n');
    if (eol != string::npos)
        line.resize(eol);
    while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
        line.pop_back();

    string reply;
    try {
        reply = _handler(line);
    } catch (...) {
        _log.error("Control command failed: %s", line.c_str());
        reply = "Error\n";
    }
    size_t sent = 0;
    while (sent < reply.length()) {
        const ssize_t n = write(fd, reply.data() + sent, reply.length() - sent);
        if (n <= 0)
            break;
        sent += n;
    }
}

    }
}
