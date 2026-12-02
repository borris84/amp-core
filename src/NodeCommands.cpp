/**
 * Copyright (C) 2026, Ampersand project contributors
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
#include <cstdio>
#include <sstream>
#include <vector>

#include "NodeCommands.h"

using namespace std;

namespace kc1fsz {
    namespace amp {

static const char* USAGE_VARIABLES = "Usage: rpt show variables <nodename>\n"
    "\tDisplay all the channel variables for a node.\n";
static const char* USAGE_STATS = "Usage: rpt stats <nodename>\n"
    "\tDisplay node statistics.\n";

NodeCommands::NodeCommands(const string& nodeNumber, const StatsCounters& counters,
    time_t startTime) 
:   _nodeConfigured(nodeNumber), _counters(counters), _startTime(startTime) {
}

string NodeCommands::_node() const {
    return _nodeConfigured.empty() ? _counters.getNodeNumber() : _nodeConfigured;
}

string NodeCommands::execute(const string& line) const {

    vector<string> w;
    {
        istringstream ss(line);
        string t;
        while (ss >> t)
            w.push_back(t);
    }
    if (w.empty())
        return "";
    const string node = _node();

    if (w[0] == "help" || (w.size() == 2 && w[0] == "rpt" && w[1] == "help")) {
        return "rpt show variables <nodename>   Display the RPT_* variables for a node\n"
               "rpt stats <nodename>            Display statistics for a node\n"
               "help                            This list\n";
    }

    if (w.size() >= 3 && w[0] == "rpt" && w[1] == "show" && w[2] == "variables") {
        if (w.size() != 4)
            return USAGE_VARIABLES;
        if (w[3] != node)
            return "Unknown node number " + w[3] + ".\n";
        return formatVariables(node, _counters.getNodeStatus());
    }

    if (w.size() >= 2 && w[0] == "rpt" && w[1] == "stats") {
        if (w.size() != 3)
            return USAGE_STATS;
        if (w[2] != node)
            return "Unknown node number " + w[2] + ".\n";
        const time_t now = time(nullptr);
        return formatStats(node, _counters.getNodeStatus(), _counters.snapshot(now), 
            _counters.getLastCommand(), (long)(now - _startTime));
    }

    return "No such command '" + line + "' (type 'help' for the commands available).\n";
}

string NodeCommands::formatVariables(const string& node, 
    const StatsCounters::NodeStatus& st) {

    // Same encoding as app_rpt: the count, then the nodes. ALINKS has each 
    // node's name, mode and K(eyed)/U(nkeyed). LINKS has the mode and the name. 
    // When there are none ALINKS is empty and LINKS is 0 (app_rpt does that).
    const unsigned n = st.links.size();
    string alinks, links = "0";
    if (n > 0) {
        alinks = to_string(n) + ",";
        links = to_string(n) + ",";
        for (unsigned i = 0; i < n; i++) {
            if (i > 0) {
                alinks += ",";
                links += ",";
            }
            alinks += st.links[i].name + st.links[i].mode + (st.links[i].keyed ? 'K' : 'U');
            links += st.links[i].mode + st.links[i].name;
        }
    }

    const string vars[][2] = {
        { "RPT_ETXKEYED", "0" },
        { "RPT_NUMLINKS", to_string(n) },
        { "RPT_LINKS", links },
        { "RPT_NUMALINKS", to_string(n) },
        { "RPT_ALINKS", alinks },
        { "RPT_AUTOPATCHUP", "0" },
        { "RPT_RXKEYED", st.rxKeyed ? "1" : "0" },
        { "RPT_TXKEYED", st.txKeyed ? "1" : "0" },
    };
    string out = "Variable listing for node " + node + ":\n";
    unsigned count = 0;
    for (const auto& v : vars) {
        out += "   " + v[0] + "=" + v[1] + "\n";
        count++;
    }
    out += "    -- " + to_string(count) + " variables\n";
    return out;
}

// app_rpt's format: hours:minutes:seconds:milliseconds
static string txTime(uint64_t ms) {
    char b[48];
    snprintf(b, sizeof(b), "%02d:%02d:%02d:%02d", (int)(ms / 3600000), 
        (int)(ms % 3600000 / 60000), (int)(ms % 60000 / 1000), (int)(ms % 1000));
    return b;
}

string NodeCommands::formatStats(const string& node, 
    const StatsCounters::NodeStatus& st, const StatsCounters::Snapshot& s,
    const string& lastCommand, long uptimeSec) {

    string o;
    auto line = [&o](const char* label, const string& value) {
        // The labels are padded with dots to a fixed width
        string l = label;
        while (l.length() < 49)
            l += ".";
        o += l + ": " + value + "\n";
    };
    o += "************************ NODE " + node + " STATISTICS *************************\n\n";
    line("Selected system state", "0");
    line("Signal on input", st.rxKeyed ? "YES" : "NO");
    line("System", "ENABLED");
    line("Parrot Mode", st.parrotMode ? "ENABLED" : "DISABLED");
    line("Scheduler", "DISABLED");
    line("Tail Time", "STANDARD");
    line("Time out timer", st.timeoutTimer ? "ENABLED" : "DISABLED");
    line("Incoming connections", "ENABLED");
    line("Time out timer state", "RESET");
    line("Time outs since system initialization", to_string(s.timeouts));
    line("Identifier state", "CLEAN");
    line("Kerchunks today", to_string(s.dailyKerchunks));
    line("Kerchunks since system initialization", to_string(s.totalKerchunks));
    line("Keyups today", to_string(s.dailyKeyups));
    line("Keyups since system initialization", to_string(s.totalKeyups));
    line("DTMF commands today", to_string(s.dailyExecdCommands));
    line("DTMF commands since system initialization", to_string(s.totalExecdCommands));
    line("Last DTMF command executed", lastCommand.empty() ? "N/A" : lastCommand);
    line("TX time today", txTime(s.dailyTxMs));
    line("TX time since system initialization", txTime(s.totalTxMs));
    {
        char b[48];
        snprintf(b, sizeof(b), "%02d:%02d:%02d", (int)(uptimeSec / 3600), 
            (int)(uptimeSec % 3600 / 60), (int)(uptimeSec % 60));
        line("Uptime", b);
    }
    // Four to a line, continued under the first
    {
        string nodes;
        const unsigned n = st.links.size();
        for (unsigned j = 0; j < n; j++) {
            nodes += st.links[j].name;
            if (j % 4 == 3)
                nodes += "\n                                                 : ";
            else if (j + 1 < n)
                nodes += ", ";
        }
        line("Nodes currently connected to us", n ? nodes : "<NONE>");
    }
    line("Autopatch", "DISABLED");
    line("Autopatch state", "DOWN");
    line("Autopatch called number", "N/A");
    line("Reverse patch/IAXRPT connected", "DOWN");
    line("User linking commands", "ENABLED");
    line("User functions", "ENABLED");
    o += "\n";
    return o;
}

    }
}
