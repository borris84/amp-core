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
#include "ConnectLog.h"
#include "NodeDatabase.h"

using namespace std;

namespace kc1fsz {
    namespace amp {

string ConnectLog::line(const ConnectEvent& e, const string& localNode, 
    const NodeDatabase* nodeDb, const EchoLinkNumber& echoLinkNumber, time_t now) {

    const bool number = !e.node.empty() && e.node.find_first_not_of("0123456789") == string::npos;
    string type, node = e.node, info;
    if (e.echoLink && !number) {
        type = "EchoLink";
        const unsigned id = echoLinkNumber ? echoLinkNumber(e.node) : 0;
        info = e.node;
        if (id) {
            // (app_rpt's number for it: 3 and six digits)
            const string s = to_string(id);
            node = "3" + string(s.size() < 6 ? 6 - s.size() : 0, '0') + s;
            info += " [EchoLink " + s + "]";
        }
    }
    else if (e.app || !number) {
        type = "Callsign";
        info = e.node.ends_with("-P") ? "Phone Portal client" : "IaxRpt or Web Transceiver client";
    }
    else {
        type = "AllStar";
        NodeDatabase::Info i;
        if (nodeDb && nodeDb->find(e.node, i))
            info = i.call + " " + i.desc + " " + i.loc;
    }
    if (!e.ip.empty())
        info += " (" + e.ip + ")";

    char date[64];
    struct tm t;
    localtime_r(&now, &t);
    strftime(date, sizeof(date), "%a %b %d %H:%M:%S %Z %Y", &t);
    const string all = string(date) + " == " + localNode + (e.up ? " Connected " : " Disconnected ") + type + " " + 
        node + " " + (!e.up ? "=v=" : e.outbound ? "=OUT=>" : "<=IN==") + " " + info;
    // One line, with one space between the words
    string r;
    for (unsigned char c : all) {
        if (c < ' ' || c == 0x7f || c == '|')
            c = ' ';
        if (c != ' ' || (!r.empty() && r.back() != ' '))
            r += (char)c;
    }
    while (!r.empty() && r.back() == ' ')
        r.pop_back();
    return r;
}

    }
}
