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
#include <algorithm>
#include <cstdio>
#include <sstream>
#include <vector>

#include <nlohmann/json.hpp>

#include "NodeCommands.h"
#include "RegistrationStatus.h"
#include "LinkList.h"

using json = nlohmann::json;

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

static vector<string> words(const string& line) {
    vector<string> w;
    istringstream ss(line);
    string t;
    while (ss >> t)
        w.push_back(t);
    return w;
}

string NodeCommands::execute(const string& line) const {
    lock_guard<mutex> g(_executeMutex);
    _perUser = false;
    return _execute(words(line), line);
}

string NodeCommands::execute(const string& line, bool canChange) const {
    lock_guard<mutex> g(_executeMutex);
    _perUser = true;
    _canChange = canChange;
    return _execute(words(line), line);
}

string NodeCommands::_execute(const vector<string>& w, const string& line) const {
    if (w.empty())
        return "";
    const string node = _node();

    if (w[0] == "help" || (w.size() == 2 && w[0] == "rpt" && w[1] == "help")) {
        string h = "rpt show variables <nodename>   Display the RPT_* variables for a node\n"
                   "rpt stats <nodename>            Display statistics for a node\n"
                   "rpt show registrations          How the registration of the nodes is doing\n";
        if (_trims)
            h += "squelch trim [<node> [<ms>|off]]  Show, or set, how much of the end of a node's\n"
                 "                                transmissions is cut off\n"
                 "squelch trim reload             Read the file of trims again\n";
        if (_emphasis)
            h += "emphasis [<node> [deemph|preemph|off]]  Show, or set, the nodes whose emphasis is\n"
                 "                                corrected: deemph for one that sounds thin and\n"
                 "                                sharp, preemph for one that sounds muffled\n"
                 "emphasis reload                 Read the file of them again\n";
        if (_denoise)
            h += "denoise [<node> [on|off]]       Show, or set, the nodes that have noise reduction\n"
                 "denoise reload                  Read the file of them again\n";
        if (_playback)
            h += "rpt playback <node> [-h] <file> ...  Play sound files to the conference. The\n"
                 "                                files after -h wait until nobody is transmitting.\n"
                 "                                No extension: .sln48, .wav, .sln16, .sln, .ulaw...\n"
                 "playback [stop]                 What is playing, or stop it all\n";
        if (_actions)
            h += "rpt cmd <node> ilink <n> [<node>]  Links: 1 disconnect, 2 monitor, 3 transceive,\n"
                 "                                6 disconnect all, 8 local monitor, +10 permanent\n"
                 "rpt fun <node> <digits>         *1, *2, *3 (and a node) or *71, as if pressed\n"
                 "calls                           Every call: mode, channel, keyed, peer, time\n"
                 "call drop <node>                Drop a node\n"
                 "call channel <node> <n>         Move a node to a channel (0 is the main one)\n"
                 "links                           The permanent links\n"
                 "channels                        Who is in each channel, on every hub\n";
        for (const auto& e : _extensions)
            h += e.help;
        h += "rpt nodes <node>, rpt lstats <node>, core show version, core show uptime\n";
        return h + "help                            This list\n";
    }

    for (const auto& e : _extensions) {
        if (w[0] == e.word || (w.size() >= 2 && w[0] == "rpt" && w[1] == e.word)) {
            vector<string> rest(w.begin() + (w[0] == "rpt" ? 2 : 1), w.end());
            string out = e.f(rest, _perUser ? _canChange : _allowActions);
            if (out.empty() || out.back() != '\n')
                out += '\n';
            return out;
        }
    }

    if (w.size() >= 3 && w[0] == "rpt" && w[1] == "show" && w[2] == "registrations")
        return w.size() == 4 && w[3] == "json" ? RegistrationStatus::toJson().dump(-1, ' ', false, 
            nlohmann::json::error_handler_t::replace) + "\n" : RegistrationStatus::toText();

    if (w.size() >= 2 && w[0] == "squelch" && w[1] == "trim")
        return _squelchTrim(w);

    if (w[0] == "emphasis")
        return _emphasisCommand(w);

    if (w[0] == "denoise")
        return _denoiseCommand(w);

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

    if (w.size() >= 3 && w[0] == "core" && w[1] == "show" && w[2] == "version")
        return _version + "\n";
    if (w.size() >= 3 && w[0] == "core" && w[1] == "show" && w[2] == "uptime") {
        const long up = (long)(time(nullptr) - _startTime);
        if (w.size() >= 4 && w[3] == "seconds")
            return "System uptime: " + to_string(up) + "\nLast reload: " + to_string(up) + "\n";
        char b[96];
        snprintf(b, sizeof(b), "System uptime: %ld days, %ld hours, %ld minutes, %ld seconds\n",
            up / 86400, up % 86400 / 3600, up % 3600 / 60, up % 60);
        return b;
    }

    // rpt nodes/lstats <node>
    if (w.size() >= 2 && w[0] == "rpt" && (w[1] == "nodes" || w[1] == "lstats")) {
        if (w.size() != 3)
            return "Usage: rpt " + w[1] + " <nodename>\n";
        if (w[2] != node)
            return "Unknown node number " + w[2] + ".\n";
        const auto st = _counters.getNodeStatus();
        return w[1] == "nodes" ? formatNodes(st) : formatLstats(st, time(nullptr));
    }

    // rpt cmd <node> ilink <n> [<node>], rpt fun <node> <digits>
    if (w.size() >= 2 && w[0] == "rpt" && (w[1] == "cmd" || w[1] == "fun")) {
        if (!_actions)
            return "Links aren't available here.\n";
        if (w[1] == "cmd" && (w.size() < 5 || w.size() > 6 || w[3] != "ilink"))
            return "Usage: rpt cmd <node> ilink <function> [<node>]\n";
        if (w[1] == "fun" && w.size() != 4)
            return "Usage: rpt fun <node> <digits>\n";
        if (w[2] != node)
            return "Unknown node number " + w[2] + ".\n";
        if (!_changesAllowed(_allowActions))
            return _refused("Links");
        if (w[1] == "fun")
            return _actions->function(w[3]);
        if (w[4].empty() || w[4].find_first_not_of("0123456789") != string::npos || w[4].size() > 3)
            return "The ilink function is a number.\n";
        return _actions->ilink((unsigned)atoi(w[4].c_str()), w.size() == 6 ? w[5] : "");
    }

    if (w[0] == "database" && w.size() >= 2)
        return _database(w, line);
    if (w[0] == "lists" || (w.size() >= 2 && w[0] == "rpt" && w[1] == "lists"))
        return _listsCommand(w);

    const string r = _hubCommand(w);
    if (!r.empty())
        return r;

    // The hub's own commands with rpt in front
    if (w.size() >= 2 && w[0] == "rpt" && (w[1] == "squelch" || w[1] == "emphasis" || w[1] == "denoise" || 
        w[1] == "calls" || w[1] == "channels" || w[1] == "call" || w[1] == "links"))
        return _execute(vector<string>(w.begin() + 1, w.end()), line);

    return "No such command '" + line + "' (type 'help' for the commands available).\n";
}

string NodeCommands::_refused(const char* what) const {
    if (_perUser)
        return string(what) + " can't be changed from here: this user or connection may only look.\n";
    return string(what) + " can't be changed through a socket that anyone can write to "
        "(see AMP_CONTROL_SOCKET_MODE).\n";
}

// ----- Lists (ASL3's database commands) ---------------------------------------

// "allowlist/506317" -> ("allowlist", "506317")
static bool splitFamily(const string& s, string& family, string& node) {
    const size_t p = s.find('/');
    if (p == string::npos)
        return false;
    family = s.substr(0, p);
    node = s.substr(p + 1);
    return !family.empty() && !node.empty();
}

// The rest of the line after the n-th word
static string restAfter(const string& line, const vector<string>& w, size_t n) {
    size_t pos = 0;
    for (size_t i = 0; i <= n && i < w.size(); i++) {
        pos = line.find(w[i], pos);
        if (pos == string::npos)
            return "";
        pos += w[i].size();
    }
    string r = line.substr(min(pos, line.size()));
    size_t a = r.find_first_not_of(" \t");
    if (a == string::npos)
        return "";
    r = r.substr(a);
    while (!r.empty() && (r.back() == ' ' || r.back() == '\t'))
        r.pop_back();
    if (r.size() >= 2 && r.front() == '"' && r.back() == '"')
        r = r.substr(1, r.size() - 2);
    return r;
}

static string showLine(const string& family, const string& node, const string& entry, const string& reason) {
    char b[256];
    snprintf(b, sizeof(b), "%-50s: %-25s\n", ("/" + family + "/" + node + "/" + entry).c_str(), reason.c_str());
    return b;
}

string NodeCommands::_database(const vector<string>& w, const string& line) const {
    if (!_lists)
        return "Database unavailable.\n";
    const string node = _node();
    const string& verb = w[1];
    string family, fnode;
    if (w.size() >= 3 && !splitFamily(w[2], family, fnode) && verb != "show")
        return "The family is <list>/<node>, ex: allowlist/" + node + ".\n";
    if (w.size() >= 3 && !family.empty()) {
        if (!NodeLists::validFamily(family))
            return "Unknown list " + family + " (allowlist, denylist, bridgeignore).\n";
        if (fnode != node)
            return "Unknown node number " + fnode + ".\n";
    }
    const bool change = verb == "put" || verb == "del" || verb == "deltree" || verb == "sync";
    if (change && !_changesAllowed(_allowLists))
        return _refused("The lists");
    string err;
    if (verb == "put") {
        if (w.size() < 4)
            return "Usage: database put <family> <key> <value>\n";
        if (!_lists->put(family, w[3], restAfter(line, w, 3), err))
            return "Failed to update entry: " + err + ".\n";
        return "Updated database successfully\n";
    }
    if (verb == "del") {
        if (w.size() != 4)
            return "Usage: database del <family> <key>\n";
        return _lists->del(family, w[3], err) ? "Database entry removed.\n" : "Database entry does not exist.\n";
    }
    if (verb == "get") {
        if (w.size() != 4)
            return "Usage: database get <family> <key>\n";
        // (call signs without regard to case)
        auto upper = [](string s) { for (auto& c : s) c = (char)toupper((unsigned char)c); return s; };
        for (const auto& e : _lists->get(family))
            if (upper(e.first) == upper(w[3]))
                return "Value: " + e.second + "\n";
        return "Database entry not found.\n";
    }
    if (verb == "deltree") {
        if (w.size() < 3)
            return "Usage: database deltree <family> [keytree]\n";
        if (w.size() >= 4) {
            const bool ok = _lists->del(family, w[3], err);
            return to_string(ok ? 1 : 0) + " database entries removed.\n";
        }
        return to_string(_lists->deltree(family, err)) + " database entries removed.\n";
    }
    if (verb == "show") {
        vector<string> fams;
        if (w.size() >= 3) {
            if (family.empty()) {
                // "database show allowlist" (no node): this node's
                if (!NodeLists::validFamily(w[2]))
                    return "0 results found.\n";
                family = w[2];
            }
            fams.push_back(family);
        } else
            fams = _lists->families();
        string r;
        unsigned n = 0;
        for (const auto& f : fams)
            for (const auto& e : _lists->get(f)) {
                if (w.size() >= 4 && e.first != w[3])
                    continue;
                r += showLine(f, node, e.first, e.second);
                n++;
            }
        return r + to_string(n) + " results found.\n";
    }
    if (verb == "sync") {
        // database sync <family>/<node> {"entry": "reason", ...}
        const string body = restAfter(line, w, 2);
        map<string, string> entries;
        try {
            auto j = json::parse(body.empty() ? "{}" : body);
            if (!j.is_object())
                return "The list is a JSON object of entry: reason.\n";
            for (auto& [k, v] : j.items())
                entries[k] = v.is_string() ? v.get<string>() : "";
        } catch (json::exception& ex) {
            return string("The list isn't valid JSON: ") + ex.what() + "\n";
        }
        if (!_lists->replace(family, entries, err) && !err.empty())
            return "Not replaced: " + err + ".\n";
        return family + " now has " + to_string(entries.size()) + " entr" + (entries.size() == 1 ? "y" : "ies") + 
            (err.empty() ? "" : " (warning: " + err + ")") + ".\n";
    }
    return "Usage: database put|del|get|show|deltree <family> ...\n";
}

string NodeCommands::_listsCommand(const vector<string>& w) const {
    if (!_lists)
        return "The lists aren't available here.\n";
    const bool asJson = (w.back() == "json");
    if (asJson) {
        json j = json::object();
        j["node"] = _node();
        j["nodePolicy"] = NodeLists::policyName(_lists->getNodePolicy());
        j["appPolicy"] = NodeLists::policyName(_lists->getAppPolicy());
        j["fingerprint"] = _lists->fingerprint();
        j["lists"] = json::object();
        for (const auto& f : _lists->families())
            j["lists"][f] = _lists->get(f);
        return j.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace) + "\n";
    }
    string r = "Node " + _node() + ": nodes " + NodeLists::policyName(_lists->getNodePolicy()) + 
        ", apps " + NodeLists::policyName(_lists->getAppPolicy()) + "\n";
    for (const char* f : { "allowlist", "denylist", "bridgeignore" }) {
        const auto l = _lists->get(f);
        r += string(f) + " (" + to_string(l.size()) + "):";
        for (const auto& e : l)
            r += " " + e.first + (e.second.empty() ? "" : " (" + e.second + ")");
        r += "\n";
    }
    return r;
}

string NodeCommands::_hubCommand(const vector<string>& w) const {
    if (w[0] == "channels" && w.size() == 1)
        return formatChannels(_counters.getNodeStatus());
    if (w[0] == "calls" && w.size() == 1)
        return formatCalls(_counters.getNodeStatus(), time(nullptr));
    if (w[0] == "links" && w.size() == 1)
        return _actions ? _actions->listLinks() : "Links aren't available here.\n";
    if (w[0] != "call")
        return "";
    const char* USAGE = "Usage: call drop <node> | call channel <node> <channel>\n";
    if (!_actions)
        return "Calls can't be changed here.\n";
    if (w.size() < 3)
        return USAGE;
    if (!_changesAllowed(_allowActions))
        return _refused("Calls");
    if (w[1] == "drop" && w.size() == 3)
        return _actions->dropCall(w[2]);
    if (w[1] == "channel" && w.size() == 4) {
        if (w[3].empty() || w[3].find_first_not_of("0123456789") != string::npos || w[3].size() > 3)
            return "The channel is a number (0 is the main channel).\n";
        return _actions->moveToChannel(w[2], (unsigned)atoi(w[3].c_str()));
    }
    return USAGE;
}

static StatsCounters::NodeStatus aslView(const StatsCounters::NodeStatus& in) {
    StatsCounters::NodeStatus st = in;
    st.links.erase(std::remove_if(st.links.begin(), st.links.end(), 
        [](const StatsCounters::Link& l) { return l.trunkChannel > 0; }), st.links.end());
    for (auto& l : st.links)
        if (l.hideKeyed) {
            l.keyed = false;
            l.keyAt = l.unkeyAt = 0;
        }
    return st;
}

static string hms(long sec) {
    if (sec < 0)
        sec = 0;
    char b[32];
    snprintf(b, sizeof(b), "%02ld:%02ld:%02ld", sec / 3600, sec % 3600 / 60, sec % 60);
    return b;
}

static string peerOf(const StatsCounters::Link& l) {
    return l.ip.empty() ? string("(none)") : l.ip;
}

static string linkedNodes(const StatsCounters::NodeStatus& st, const char* sep) {
    // Its links, and the nodes that they say are linked to them (as app_rpt)
    LinkListBuilder b;
    for (const auto& l : st.links)
        b.add(l.mode, l.name);
    for (const auto& l : st.links)
        b.addBehind(l.mode, l.report);
    vector<string> v = b.items();
    sort(v.begin(), v.end(), [](const string& a, const string& b) { 
        return a.substr(1) < b.substr(1); });
    if (v.empty())
        return "<NONE>";
    string r;
    for (size_t i = 0; i < v.size(); i++)
        r += (i ? sep : "") + v[i];
    return r;
}

string NodeCommands::formatXStat(const string& node, const StatsCounters::NodeStatus& stIn, 
    time_t now) {
    // (a hub's channel calls to other hubs aren't links to ASL tools)
    const StatsCounters::NodeStatus st = aslView(stIn);
    string r = "Node: " + node + "\n";
    for (const auto& l : st.links) {
        char b[160];
        snprintf(b, sizeof(b), "Conn: %-10s%-20s%-12d%-11s%-20s%-20s\n", l.name.c_str(), 
            peerOf(l).c_str(), 0, l.outbound ? "OUT" : "IN", 
            hms(l.connectedAt ? (long)(now - l.connectedAt) : 0).c_str(),
            l.mode == 'C' ? "CONNECTING" : "ESTABLISHED");
        r += b;
    }
    r += "LinkedNodes: " + linkedNodes(st, ", ") + "\n";
    // The variables, as "Var: NAME=value"
    const string vars = formatVariables(node, st);
    istringstream ss(vars);
    string line;
    while (getline(ss, line)) {
        const size_t p = line.find("RPT_");
        if (p != string::npos)
            r += "Var: " + line.substr(p) + "\n";
    }
    // The states that app_rpt shows (no transmitter, autopatch, scheduler or 
    // ID here, so they are the "off"/"clean" values)
    r += string("parrot_ena: ") + (st.parrotMode ? "1" : "0") + "\n";
    r += "sys_ena: 0\ntot_ena: 0\nlink_ena: 0\npatch_ena: 1\npatch_state: 4\n"
         "sch_ena: 0\nuser_funs: 0\ntail_type: 0\niconns: 0\ntot_state: 2\n"
         "ider_state: 2\ntel_mode: 3\n";
    return r;
}

string NodeCommands::formatSawStat(const string& node, const StatsCounters::NodeStatus& stIn, 
    time_t now) {
    // (a hub's channel calls to other hubs aren't links to ASL tools)
    const StatsCounters::NodeStatus st = aslView(stIn);
    string r = "Node: " + node + "\n";
    for (const auto& l : st.links) {
        if (l.mode == 'C')
            continue;
        r += "Conn: " + l.name + " " + (l.keyed ? "1" : "0") + " " + 
            to_string(l.keyAt ? (long)(now - l.keyAt) : -1L) + " " +
            to_string(l.unkeyAt ? (long)(now - l.unkeyAt) : -1L) + "\n";
    }
    return r;
}

string NodeCommands::formatLstats(const StatsCounters::NodeStatus& stIn, time_t now) {
    // (a hub's channel calls to other hubs aren't links to ASL tools)
    const StatsCounters::NodeStatus st = aslView(stIn);
    string r = "NODE      PEER                RECONNECTS  DIRECTION  CONNECT TIME        CONNECT STATE\n"
               "----      ----                ----------  ---------  ------------        -------------\n";
    for (const auto& l : st.links) {
        char b[160];
        snprintf(b, sizeof(b), "%-10s%-20s%-12d%-11s%-20s%s\n", l.name.c_str(), peerOf(l).c_str(), 0,
            l.outbound ? "OUT" : "IN", (hms(l.connectedAt ? (long)(now - l.connectedAt) : 0) + ":000").c_str(),
            l.mode == 'C' ? "CONNECTING" : "ESTABLISHED");
        r += b;
    }
    return r;
}

string NodeCommands::formatChannels(const StatsCounters::NodeStatus& st) {
    if (st.channels.empty())
        return "Nobody is in a channel (or channels are off).\n";
    string r;
    for (const auto& ch : st.channels) {
        r += ch.channel ? "Channel " + to_string(ch.channel) + ":" : string("Main:");
        string here, there;
        for (const auto& m : ch.members) {
            string who = m.node + (m.talker.empty() || m.talker == m.node ? "" : " (" + m.talker + ")");
            if (m.hub.empty())
                here += " " + who;
            else
                there += " " + who + " @" + m.hub;
        }
        r += here + (there.empty() ? "" : (here.empty() ? "" : ";") + string(" other hubs:") + there) + "\n";
    }
    return r;
}

string NodeCommands::formatNodes(const StatsCounters::NodeStatus& stIn) {
    // (a hub's channel calls to other hubs aren't links to ASL tools)
    const StatsCounters::NodeStatus st = aslView(stIn);
    return "\n************************* CONNECTED NODES *************************\n\n" + 
        linkedNodes(st, ", ") + "\n\n";
}

string NodeCommands::formatCalls(const StatsCounters::NodeStatus& st, time_t now) {
    if (st.links.empty())
        return "No calls.\n";
    string r = "NODE            MODE         CH  KEYED  PEER                   DIR  CONNECTED  LAST KEYED\n";
    for (const auto& l : st.links) {
        const string modeStr = !l.bridging.empty() ? string("bridging") : l.timedOut ? string("timed out") : l.broadcastMuted ? string("not heard") : 
            l.dtmfMuted ? string("DTMF mute") : l.noiseMuted ? string("noise mute") : l.trunkChannel ? "trunk ch " + to_string(l.trunkChannel) : 
            l.trunk ? string("trunk") : l.mode == 'C' ? "connecting" : l.mode == 'R' ? "monitor" : "transceive";
        const char* mode = modeStr.c_str();
        char b[200];
        snprintf(b, sizeof(b), "%-15s %-11s%s %3u  %-5s  %-22s %-4s %-10s %s\n", l.name.c_str(), mode,
            l.permanent ? "P" : " ", l.channel, l.keyed ? "yes" : "", 
            l.ip.empty() ? "" : (l.ip + ":" + to_string(l.port)).c_str(),
            l.outbound ? "out" : "in", hms(l.connectedAt ? (long)(now - l.connectedAt) : 0).c_str(),
            l.keyAt ? (hms((long)(now - l.keyAt)) + " ago").c_str() : "never");
        r += b;
    }
    return r + "    -- " + to_string(st.links.size()) + " call" + (st.links.size() == 1 ? "" : "s") + 
        " (P: permanent link)\n";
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
    if (!_changesAllowed(_allowPlayback))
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
    if (!_changesAllowed(_allowTrimChanges))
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

string NodeCommands::_emphasisCommand(const vector<string>& w) const {
    if (!_emphasis)
        return "The emphasis correction isn't available.\n";
    const auto count = [this]() { 
        const size_t n = _emphasis->all().size();
        return to_string(n) + " node" + (n == 1 ? "" : "s"); 
    };
    const auto name = [](unsigned kind) { 
        return string(kind == 1 ? "de-emphasis" : kind == 2 ? "pre-emphasis" : "no emphasis correction"); };
    if (w.size() == 1) {
        const auto all = _emphasis->all();
        if (all.empty())
            return "No node has its emphasis corrected.\n";
        string r = "Emphasis correction:\n";
        for (const auto& t : all) {
            char b[64];
            snprintf(b, sizeof(b), "   %-15s %s\n", t.first.c_str(), name(t.second).c_str());
            r += b;
        }
        return r + "    -- " + count() + "\n";
    }
    if (w.size() == 2 && w[1] == "reload") {
        string err;
        if (!_emphasis->reload(err))
            return "Not loaded: " + err + ". The nodes that have it stay.\n";
        return "Read again from " + _emphasis->getPath() + ": " + count() + ".\n";
    }
    const string& node = w[1];
    if (!SquelchTrim::validNode(node))
        return "\"" + node + "\" isn't a node number or call sign.\n";
    if (w.size() == 2)
        return "Node " + node + ": " + name(_emphasis->get(node)) + "\n";
    const string& to = w[2];
    const int kind = to == "deemph" || to == "de" ? 1 : to == "preemph" || to == "pre" ? 2 : to == "off" ? 0 : -1;
    if (w.size() > 3 || kind < 0)
        return "Usage: emphasis [<node> [deemph|preemph|off]]\n";
    if (!_changesAllowed(_allowEmphasisChanges))
        return "The emphasis correction can't be changed through a socket that anyone can write to "
            "(see AMP_CONTROL_SOCKET_MODE).\n";
    string err;
    if (!_emphasis->set(node, (unsigned)kind, err))
        return err + ".\n";
    string r = "Node " + node + ": " + name((unsigned)kind) + " (from their next transmission)\n";
    if (!err.empty())
        r += "Warning: " + err + ".\n";
    return r;
}

string NodeCommands::_denoiseCommand(const vector<string>& w) const {
    if (!_denoise)
        return "Noise reduction isn't available.\n";
    const auto count = [this]() { 
        const size_t n = _denoise->all().size();
        return to_string(n) + " node" + (n == 1 ? "" : "s"); 
    };
    if (w.size() == 1) {
        const auto all = _denoise->all();
        if (all.empty())
            return "No node has noise reduction.\n";
        string r = "Noise reduction:\n";
        for (const auto& t : all)
            r += "   " + t.first + "\n";
        return r + "    -- " + count() + "\n";
    }
    if (w.size() == 2 && w[1] == "reload") {
        string err;
        if (!_denoise->reload(err))
            return "Not loaded: " + err + ". The nodes that have it stay.\n";
        return "Read again from " + _denoise->getPath() + ": " + count() + ".\n";
    }
    const string& node = w[1];
    if (!SquelchTrim::validNode(node))
        return "\"" + node + "\" isn't a node number or call sign.\n";
    if (w.size() == 2)
        return "Node " + node + ": noise reduction " + (_denoise->get(node) ? "on" : "off") + "\n";
    if (w.size() > 3 || (w[2] != "on" && w[2] != "off"))
        return "Usage: denoise [<node> [on|off]]\n";
    if (!_changesAllowed(_allowDenoiseChanges))
        return "Noise reduction can't be changed through a socket that anyone can write to "
            "(see AMP_CONTROL_SOCKET_MODE).\n";
    string err;
    if (!_denoise->set(node, w[2] == "on" ? 1 : 0, err))
        return err + ".\n";
    string r = "Node " + node + ": noise reduction " + w[2] + " (from their next transmission)\n";
    if (!err.empty())
        r += "Warning: " + err + ".\n";
    return r;
}

string NodeCommands::formatVariables(const string& node, 
    const StatsCounters::NodeStatus& stIn) {
    // (a hub's channel calls to other hubs aren't links to ASL tools)
    const StatsCounters::NodeStatus st = aslView(stIn);

    // Same encoding as app_rpt: the count, then the nodes. ALINKS has each 
    // node's name, mode and K(eyed)/U(nkeyed): only the nodes linked here directly. 
    // LINKS has the mode and the name, and the nodes behind the links as well. 
    // When there are none ALINKS is empty and LINKS is 0 (app_rpt does that).
    const unsigned n = st.links.size();
    string alinks, links = "0";
    LinkListBuilder all;
    if (n > 0) {
        alinks = to_string(n);
        for (const auto& l : st.links) {
            alinks += "," + l.name + l.mode + (l.keyed ? 'K' : 'U');
            all.add(l.mode, l.name);
        }
        for (const auto& l : st.links)
            all.addBehind(l.mode, l.report);
        links = to_string(all.items().size()) + "," + all.str();
    }

    const string vars[][2] = {
        { "RPT_ETXKEYED", "0" },
        { "RPT_NUMLINKS", to_string(all.items().size()) },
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
    const StatsCounters::NodeStatus& stIn, const StatsCounters::Snapshot& s,
    const string& lastCommand, long uptimeSec) {
    // (a hub's channel calls to other hubs aren't links to ASL tools)
    const StatsCounters::NodeStatus st = aslView(stIn);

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
