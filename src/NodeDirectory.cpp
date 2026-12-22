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
#include <sstream>

#include "NodeDirectory.h"

using namespace std;

namespace kc1fsz {
    namespace amp {

const NodeDirectory::Entry* NodeDirectory::find(const string& number) const {
    for (const auto& e : _entries)
        if (numberOf(e) == number)
            return &e;
    return nullptr;
}

string NodeDirectory::nodeOf(const vector<string>& w) {
    if (w.size() >= 3 && w[0] == "node")
        return w[1];
    if (w.size() >= 4 && w[0] == "rpt" && w[1] == "show" && w[2] == "variables")
        return w[3];
    // rpt stats/lstats/nodes/cmd/fun/playback <node> ...
    if (w.size() >= 3 && w[0] == "rpt" && (w[1] == "stats" || w[1] == "lstats" ||
        w[1] == "nodes" || w[1] == "cmd" || w[1] == "fun" || w[1] == "playback" ||
        w[1] == "xnode")) {
        for (size_t i = 2; i < w.size(); i++)
            if (!w[i].empty() && w[i][0] != '-')
                return w[i];
    }
    // database put|del|get|show|deltree|sync allowlist/<node> ...
    if (w.size() >= 3 && w[0] == "database") {
        const size_t p = w[2].find('/');
        if (p != string::npos)
            return w[2].substr(p + 1);
    }
    // playback [-h] <node> ...
    if (w.size() >= 2 && w[0] == "playback") {
        for (size_t i = 1; i < w.size(); i++)
            if (!w[i].empty() && w[i][0] != '-')
                return (w[i] == "stop" || w[i] == "status") ? "" : w[i];
    }
    return "";
}

string NodeDirectory::_route(const string& line, bool perUser, bool canChange) const {
    if (_entries.empty())
        return "No nodes.\n";
    vector<string> w;
    {
        istringstream ss(line);
        string t;
        while (ss >> t)
            w.push_back(t);
    }
    if (w.size() == 2 && w[0] == "rpt" && w[1] == "localnodes") {
        string r = "\nNode\n----\n";
        for (const auto& e : _entries)
            r += numberOf(e) + "\n";
        return r + "\n";
    }
    string cmd = line;
    string node = nodeOf(w);
    if (!w.empty() && w[0] == "node") {
        if (w.size() < 3)
            return "Usage: node <node> <command>\n";
        // Everything after "node <number>"
        const size_t p = line.find(w[1], line.find("node") + 4);
        cmd = line.substr(p + w[1].size());
    }
    const Entry* e = node.empty() ? &_entries.front() : find(node);
    if (!e)
        return "Unknown node number " + node + ".\n";
    string r = perUser ? e->commands->execute(cmd, canChange) : e->commands->execute(cmd);
    if (_entries.size() > 1 && !w.empty() && (w[0] == "help" || (w.size() == 2 && w[1] == "help")))
        r += "node <node> <command>          Any command, for another node here\n"
             "rpt localnodes                  The nodes here\n";
    return r;
}

    }
}
