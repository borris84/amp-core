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
 *
 * amp-rx: sends a command to a running node (asl-parrot, amp-hub or 
 * amp-server) and prints the reply. The way "asterisk -rx" is used with app_rpt:
 *
 *   amp-rx "rpt show variables 61057"
 *   amp-rx rpt stats 61057
 *
 * Each program installs its own copy (asl-parrot-rx, amp-hub-rx, amp-server-rx,
 * built with AMP_RX_NAME and AMP_RX_SOCKET) so that they can be installed 
 * together. The socket is found in this order: -s <path>, the AMP_CONTROL_SOCKET 
 * environment variable, then the standard location of the program that this 
 * copy belongs to (a plain amp-rx tries all three).
 *
 * Exit status: 0 on success, 1 if the node can't be reached, 2 for bad usage.
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <string>

using namespace std;

#ifndef AMP_RX_NAME
#define AMP_RX_NAME "amp-rx"
#endif
#ifdef AMP_RX_SOCKET
static const char* DEFAULTS[] = { AMP_RX_SOCKET };
#else
static const char* DEFAULTS[] = { "/run/asl-parrot/control.sock", "/run/amp-hub/control.sock", 
    "/run/amp-server/control.sock" };
#endif

static int connectTo(const string& path) {
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    if (path.length() >= sizeof(addr.sun_path)) {
        errno = ENAMETOOLONG;
        return -1;
    }
    strcpy(addr.sun_path, path.c_str());
    const int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0)
        return -1;
    if (connect(fd, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
        const int e = errno;
        close(fd);
        errno = e;
        return -1;
    }
    return fd;
}

int main(int argc, char** argv) {

    string path;
    string command;
    int i = 1;
    if (i < argc && strcmp(argv[i], "-s") == 0) {
        if (i + 1 >= argc) {
            fprintf(stderr, "Usage: " AMP_RX_NAME " [-s socket] command...\n");
            return 2;
        }
        path = argv[i + 1];
        i += 2;
    }
    for (; i < argc; i++) {
        if (!command.empty())
            command += " ";
        command += argv[i];
    }
    if (command.empty() || command == "-h" || command == "--help") {
        fprintf(stderr, "Usage: " AMP_RX_NAME " [-s socket] command...\n"
            "  ex: " AMP_RX_NAME " \"rpt show variables 61057\"\n"
            "      " AMP_RX_NAME " rpt stats 61057\n"
            "      " AMP_RX_NAME " help\n");
        return 2;
    }

    if (path.empty() && getenv("AMP_CONTROL_SOCKET") && getenv("AMP_CONTROL_SOCKET")[0])
        path = getenv("AMP_CONTROL_SOCKET");

    int fd = -1;
    if (!path.empty()) {
        fd = connectTo(path);
        if (fd < 0) {
            fprintf(stderr, "Unable to connect to %s: %s\n", path.c_str(), strerror(errno));
            return 1;
        }
    } else {
        for (const char* d : DEFAULTS) {
            fd = connectTo(d);
            if (fd >= 0)
                break;
        }
        if (fd < 0) {
            fprintf(stderr, "Unable to find a running node (tried %s). "
                "Use -s or AMP_CONTROL_SOCKET.\n", DEFAULTS[0]);
            return 1;
        }
    }

    command += "\n";
    size_t sent = 0;
    while (sent < command.length()) {
        const ssize_t n = write(fd, command.data() + sent, command.length() - sent);
        if (n <= 0) {
            fprintf(stderr, "Unable to send: %s\n", strerror(errno));
            return 1;
        }
        sent += n;
    }
    shutdown(fd, SHUT_WR);
    char buf[4096];
    ssize_t n;
    while ((n = read(fd, buf, sizeof(buf))) > 0)
        fwrite(buf, 1, n, stdout);
    close(fd);
    return 0;
}
