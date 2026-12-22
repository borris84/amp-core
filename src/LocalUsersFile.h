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

#include <ctime>
#include <map>
#include <string>
#include <vector>

#include "kc1fsz-tools/Log.h"
#include "LineIAX2.h"

namespace kc1fsz {

    namespace amp {

/**
 * The local IAX users, from a file like iax.conf (see docs/user.md):
 *
 *   [n2dyi]
 *   secret = a-long-random-secret
 *   callsign = N2DYI         ; (or none: the callsign in the caller ID)
 *   callsigns = N2DYI, K6DLK ; with the caller ID's: only these
 *   nodes = 503685           ; the nodes it may call (default: all)
 *   calltoken = no           ; for clients that can't do call tokens
 *
 * It's read again when it changes (looked at every 2 s at most), so users are
 * added and taken away without a restart. A file that isn't there is no users.
 */
class LocalUsersFile : public LocalIAXUsers {
public:

    // reserved: names that aren't users (radio, allstar-public, the trunk user)
    LocalUsersFile(Log& log, const std::string& path, const std::vector<std::string>& reserved);

    bool any() override;
    bool find(const char* name, LocalIAXUser& user) override;

    // Reads it again if it changed
    void check();

    // The file's text to users; problems go into errors ("line 3: ...")
    static void parse(const std::string& text, const std::vector<std::string>& reserved,
        std::map<std::string, LocalIAXUser>& users, std::vector<std::string>& errors);

    const std::string& path() const { return _path; }

private:

    Log& _log;
    const std::string _path;
    const std::vector<std::string> _reserved;
    std::map<std::string, LocalIAXUser> _users;
    time_t _lastCheck = 0;
    bool _seen = false;
    // What the file was when it was read: a change in any of these reads it again
    long long _mtimeNs = -1, _size = -1, _inode = -1;
};

    }
}
