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
#include <functional>
#include <string>

namespace kc1fsz {
    namespace amp {

class NodeDatabase;

/** A call that came up or went away (see Bridge::setConnectTap()) */
struct ConnectEvent {
    bool up = true;
    // The node number, or a call sign
    std::string node;
    std::string ip;
    // We made the call
    bool outbound = false;
    // An app or a phone (node is a call sign)
    bool app = false;
    // An EchoLink station (node is a call sign)
    bool echoLink = false;
};

/**
 * The lines of Supermon's connection log, as its smlogger script writes them (that is run by 
 * app_rpt's connpgm and discpgm, and Supermon shows the file):
 *
 *   Tue Dec 29 09:15:02 EST 2026 == 503681 Connected AllStar 2000 <=IN== W1AW ARRL Newington, CT (192.0.2.1)
 *   Tue Dec 29 09:20:41 EST 2026 == 503681 Disconnected AllStar 2000 =v= W1AW ARRL Newington, CT (192.0.2.1)
 *
 * <=IN== they connected to us, =OUT=> we connected to them, =v= disconnected.
 */
class ConnectLog {
public:

    /** @param call An EchoLink station's call sign. @returns its number, 0 if it isn't known */
    using EchoLinkNumber = std::function<unsigned(const std::string& call)>;

    /** @param nodeDb Who a node belongs to (or null) */
    static std::string line(const ConnectEvent& e, const std::string& localNode, 
        const NodeDatabase* nodeDb, const EchoLinkNumber& echoLinkNumber, time_t now);
};

    }
}
