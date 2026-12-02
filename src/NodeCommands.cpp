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
        string h = "rpt show variables <nodename>   Display the RPT_* variables for a node\n"
                   "rpt stats <nodename>            Display statistics for a node\n";
        if (_trims)
            h += "squelch trim [<node> [<ms>|off]]  Show, or set, how much of the end of a node's\n"
                 "                                transmissions is cut off\n"
                 "squelch trim reload             Read the file of trims again\n";
        if (_playback)
            h += "rpt playback <node> [-h] <file> ...  Play sound files to the conference. The\n"
                 "                                files after -h wait until nobody is transmitting.\n"
                 "                                No extension: .sln48, .wav, .sln16, .sln, .ulaw...\n"
                 "playback [stop]                 What is playing, or stop it all\n";
        return h + "help                            This list\n";
    }

    if (w.size() >= 2 && w[0] == "squelch" && w[1] == "trim")
        return _squelchTrim(w);

    if (w[0] == "playback")
        return _playbackCommand(vector<string>(w.begin() + 1, w.end()));
    if (w.size() >= 2 && w[0] == "rpt" && w[1] == "playback")
        return _playbackCommand(vector<string>(w.begin() + 2, w.end()));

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

string NodeCommands::_playbackCommand(const vector<string>& args) const {
    if (!_playback)
        return "Playback isn't available.\n";
    const char* USAGE = "Usage: rpt playback <node> [-h] <file> [[-h] <file> ...]\n"
        "\tPlays the files to the conference, one after another. The files after\n"
        "\t-h wait until nobody is transmitting. A file without an extension is\n"
        "\tlooked for as .sln48, .wav, .sln16, .sln, .ulaw and the other types.\n";
    if (args.empty() || (args.size() == 1 && args[0] == "status"))
        return _playback->status();
    if (!_allowPlayback)
        return "Playback can't be used through a socket that anyone can write to "
            "(see AMP_CONTROL_SOCKET_MODE).\n";
    if (args.size() == 1 && args[0] == "stop") {
        const unsigned n = _playback->clear();
        return n ? "Stopped (" + to_string(n) + " file" + (n == 1 ? "" : "s") + " taken away).\n" :
            string("Nothing was playing.\n");
    }
    string node;
    bool held = false;
    vector<PlaybackQueue::Request> files;
    for (const auto& a : args) {
        if (a == "-h") {
            held = true;
            continue;
        }
        if (!a.empty() && a[0] == '-')
            return "Unknown option " + a + ".\n" + USAGE;
        if (node.empty()) {
            node = a;
            continue;
        }
        PlaybackQueue::Request r;
        r.name = a;
        r.held = held;
        files.push_back(r);
    }
    if (files.empty())
        return USAGE;
    if (node != _node())
        return "Unknown node number " + node + ".\n";
    string reply;
    _playback->add(files, reply);
    if (reply.empty() || reply.back() != '\n')
        reply += "\n";
    return reply;
}

string NodeCommands::_squelchTrim(const vector<string>& w) const {
    if (!_trims)
        return "The squelch trim isn't available.\n";
    const char* USAGE = "Usage: squelch trim [<node> [<milliseconds>|off]]\n";
    if (w.size() == 2) {
        const auto all = _trims->all();
        if (all.empty())
            return "No node has a squelch trim.\n";
        string r = "Squelch trim (the end of each transmission that is cut off):\n";
        for (const auto& t : all) {
            char b[64];
            snprintf(b, sizeof(b), "   %-15s %u ms\n", t.first.c_str(), t.second);
            r += b;
        }
        return r + "    -- " + to_string(all.size()) + " node" + (all.size() == 1 ? "" : "s") + "\n";
    }
    if (w.size() > 4)
        return USAGE;
    // (the file is read again by itself when it changes, this is for when you don't want to wait)
    if (w.size() == 3 && w[2] == "reload") {
        string err;
        if (!_trims->reload(err))
            return "Not loaded: " + err + ". The trims that are in use stay.\n";
        return "Read again from " + _trims->getPath() + ": " + to_string(_trims->all().size()) + 
            " node" + (_trims->all().size() == 1 ? "" : "s") + ".\n";
    }
    const string& node = w[2];
    if (!SquelchTrim::validNode(node))
        return "\"" + node + "\" isn't a node number or call sign.\n";
    if (w.size() == 3) {
        const unsigned ms = _trims->get(node);
        return "Node " + node + ": " + (ms ? to_string(ms) + " ms" : string("no trim")) + "\n";
    }
    if (!_allowTrimChanges)
        return "The squelch trim can't be changed through a socket that anyone can write to "
            "(see AMP_CONTROL_SOCKET_MODE).\n";
    unsigned ms = 0;
    if (w[3] != "off" && w[3] != "none") {
        if (w[3].find_first_not_of("0123456789") != string::npos || w[3].size() > 6)
            return "The trim is a number of milliseconds from 0 to " + to_string(SquelchTrim::MAX_MS) + 
                ", or off.\n";
        ms = (unsigned)atoi(w[3].c_str());
    }
    string err;
    if (!_trims->set(node, ms, err) && !err.empty())
        return err + ".\n";
    string r = "Node " + node + ": " + (ms ? to_string(ms) + " ms" : string("no trim")) + 
        " (from their next transmission)\n";
    if (!err.empty())
        r += "Warning: " + err + ".\n";
    return r;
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
