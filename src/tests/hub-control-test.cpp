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
 * Tests for the links file, HubActions, the link/call commands and the
 * AMI protocol (as allmon3 uses it).
 */
#include <sys/stat.h>
#include <unistd.h>

#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <regex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "kc1fsz-tools/linux/MTLog.h"

#include "LinksFile.h"
#include "HubActions.h"
#include "NodeCommands.h"
#include "AmiServer.h"
#include "NodeDirectory.h"
#include "NodeLists.h"
#include "NoiseBook.h"

using namespace std;
using namespace kc1fsz;
using namespace kc1fsz::amp;

static const string DIR = "/tmp/amp-hub-control-test";

static void write(const string& path, const string& s) {
    ofstream f(path);
    f << s;
}
static string slurp(const string& path) {
    ifstream f(path);
    return string((istreambuf_iterator<char>(f)), istreambuf_iterator<char>());
}
static bool has(const string& s, const string& what) {
    if (s.find(what) == string::npos) {
        cout << "MISSING [" << what << "] IN:\n" << s << endl;
        return false;
    }
    return true;
}

// Records what it is asked to do
class FakeActions : public NodeActions {
public:
    vector<string> log;
    string ilink(unsigned f, const string& node) override {
        log.push_back("ilink " + to_string(f) + " " + node);
        return "ok ilink\n";
    }
    string function(const string& d) override { log.push_back("fun " + d); return "ok fun\n"; }
    string dropCall(const string& n) override { log.push_back("drop " + n); return "ok drop\n"; }
    string moveToChannel(const string& n, unsigned c) override {
        log.push_back("move " + n + " " + to_string(c)); return "ok move\n";
    }
    string listLinks() override { return "the links\n"; }
};

static StatsCounters::NodeStatus sampleStatus(time_t now) {
    StatsCounters::NodeStatus st;
    st.rxKeyed = true;
    StatsCounters::Link a;
    a.name = "2000"; a.mode = 'T'; a.keyed = true; a.ip = "10.0.0.2"; a.port = 4569;
    a.outbound = true; a.connectedAt = now - 3723; a.keyAt = now - 5; a.unkeyAt = now - 9;
    a.permanent = true;
    StatsCounters::Link b;
    b.name = "1999"; b.mode = 'R'; b.ip = "10.0.0.3"; b.connectedAt = now - 60;
    b.unkeyAt = now - 30; b.keyAt = now - 40; b.channel = 2;
    StatsCounters::Link c;
    c.name = "3000"; c.mode = 'C'; c.outbound = true; c.connectedAt = now - 2;
    StatsCounters::Link d;
    d.name = "W1AW"; d.mode = 'T'; d.ip = "192.168.1.9"; d.connectedAt = now - 10; d.app = true;
    st.links = { a, b, c, d };
    return st;
}

int main(int, const char**) {
    MTLog log;
    mkdir(DIR.c_str(), 0755);

    // ----- LinksFile
    {
        assert(LinksFile::nodeOf("2000") == "2000");
        assert(LinksFile::nodeOf("iax:radio@1.2.3.4:4569/2000,NONE") == "2000");
        assert(LinksFile::nodeOf("radio@1.2.3.4:4569/2001") == "2001");
        const string path = DIR + "/links.json";
        remove(path.c_str());
        LinksFile lf;
        string err;
        assert(lf.load(path, err));
        assert(lf.all().empty());
        LinksFile::Link l;
        l.node = "2000"; l.mode = 'T'; l.trunk = true; l.target = "iax:radio@1.2.3.4:4569/2000,NONE";
        assert(lf.set(l, err) && err.empty());
        l.node = "1999"; l.mode = 'R'; l.trunk = false; l.target = "";
        assert(lf.set(l, err));
        const string saved = slurp(path);
        cout << saved;
        assert(has(saved, "\"trunk\": true") && has(saved, "\"mode\": \"R\""));
        // Our own save isn't read back
        assert(!lf.reloadIfChanged(err) && err.empty());
        // Another reader sees the same
        LinksFile lf2;
        assert(lf2.load(path, err));
        assert(lf2.all() == lf.all());
        // Hand edits
        this_thread::sleep_for(chrono::milliseconds(20));
        write(path, R"({"links": [{"node": "506317", "mode": "T", "trunk": true}, {"node": "W1AW"}]})");
        assert(lf.reloadIfChanged(err));
        assert(lf.all().size() == 2 && lf.all()[1].mode == 'T');
        // Mistakes keep what there was
        const char* bad[] = {
            R"({"links": [{"node": "1", "mode": "X"}]})",
            R"({"links": [{"mode": "T"}]})",
            R"({"links": [{"node": "1"}, {"node": "1"}]})",
            R"({"links": [{"node": "bad node"}]})",
            R"({"links": {}})",
            "nope",
        };
        for (const char* b : bad) {
            this_thread::sleep_for(chrono::milliseconds(20));
            write(path, b);
            err.clear();
            assert(!lf.reloadIfChanged(err));
            cout << "Rejected: " << err << endl;
            assert(!err.empty());
            assert(lf.all().size() == 2);
        }
        assert(lf.remove("W1AW", err));
        assert(!lf.remove("W1AW", err));
        LinksFile::Link found;
        assert(lf.find("506317", found) && found.trunk);
    }

    // ----- Shared channels: the numbers that channel calls dial
    {
        string n = "506317+ch2";
        assert(LinksFile::splitTrunkChannel(n) == 2 && n == "506317");
        n = "506317";
        assert(LinksFile::splitTrunkChannel(n) == 0 && n == "506317");
        n = "506317+ch12";
        assert(LinksFile::splitTrunkChannel(n) == 12 && n == "506317");
        for (const char* bad : { "506317+ch", "506317+ch0", "506317+chx", "506317+ch123" }) {
            n = bad;
            assert(LinksFile::splitTrunkChannel(n) == -1);
        }
        assert(LinksFile::channelTarget("iax:amptrunk@1.2.3.4:4569/506317,secret", 3) ==
            "iax:amptrunk@1.2.3.4:4569/506317+ch3,secret");
        assert(LinksFile::channelTarget("iax:amptrunk@1.2.3.4:4569/506317", 3) ==
            "iax:amptrunk@1.2.3.4:4569/506317+ch3");
        assert(LinksFile::channelTarget("506317", 9) == "506317+ch9");
    }

    // ----- Allow/deny lists
    {
        const string path = DIR + "/lists.json";
        remove(path.c_str());
        NodeLists l;
        string err, why;
        assert(l.load(path, err));
        // Open by default: anybody but the denylist
        assert(l.admits(false, "2000", why) && l.admits(true, "W1AW", why));
        assert(l.put("denylist", "w1aw", "bad", err));
        assert(!l.admits(true, "W1AW", why));
        cout << "Refused: " << why << endl;
        // Nodes allowlist only, apps open (the user's core)
        l.setPolicies(NodeLists::Policy::ALLOWLIST, NodeLists::Policy::OPEN);
        assert(!l.admits(false, "2000", why) && has(why, "isn't on the allowlist"));
        assert(l.put("allowlist", "2000", "spoke", err));
        assert(l.admits(false, "2000", why));
        assert(l.admits(true, "K1ABC", why));
        // The denylist wins
        assert(l.put("denylist", "2000", "", err) && !l.admits(false, "2000", why));
        assert(l.del("denylist", "2000", err) && l.admits(false, "2000", why));
        assert(!l.del("denylist", "2000", err));
        assert(!l.put("nolist", "1", "", err) && !l.put("allowlist", "bad entry", "", err));
        // Kept in the file, read back by another
        NodeLists l2;
        assert(l2.load(path, err));
        assert(l2.get("allowlist").at("2000") == "spoke" && l2.has("denylist", "W1AW"));
        // The fingerprint matches amp-central's (db.lists_fingerprint)
        NodeLists l3;
        assert(l3.load(DIR + "/lists3.json", err));
        assert(l3.replace("allowlist", { { "506310", "spoke" } }, err));
        assert(l3.replace("denylist", { { "W1AW", "" } }, err));
        cout << "Fingerprint: " << l3.fingerprint() << endl;
        assert(l3.fingerprint() == "952059edec304abd");
        remove((DIR + "/lists3.json").c_str());

        // ASL3's commands
        StatsCounters counters;
        NodeCommands cmds("61057", counters, time(nullptr));
        assert(cmds.execute("database show") == "Database unavailable.\n");
        cmds.setLists(&l, true);
        assert(cmds.execute("database put allowlist/61057 63001 \"Reason Here\"") == "Updated database successfully\n");
        string show = cmds.execute("database show allowlist/61057");
        cout << show;
        assert(has(show, "/allowlist/61057/63001") && has(show, ": Reason Here") && has(show, "results found."));
        assert(cmds.execute("database get allowlist/61057 63001") == "Value: Reason Here\n");
        assert(cmds.execute("database del allowlist/61057 63001") == "Database entry removed.\n");
        assert(cmds.execute("database del allowlist/61057 63001") == "Database entry does not exist.\n");
        assert(has(cmds.execute("database put allowlist/99 1 x"), "Unknown node number 99"));
        assert(has(cmds.execute("database put blocklist/61057 1 x"), "Unknown list"));
        assert(has(cmds.execute("database sync denylist/61057 {\"1999\":\"abuse\",\"K1XYZ\":\"\"}"), "denylist now has 2 entries"));
        assert(l.has("denylist", "1999") && !l.has("denylist", "W1AW"));
        assert(has(cmds.execute("database deltree denylist/61057"), "2 database entries removed"));
        string lj = cmds.execute("lists json");
        cout << lj;
        assert(has(lj, "\"nodePolicy\":\"allowlist\"") && has(lj, "\"appPolicy\":\"open\""));
        cout << cmds.execute("lists");
        // Looking is fine for a user that may only look; changing isn't
        assert(has(cmds.execute("database show", false), "results found"));
        assert(has(cmds.execute("database put allowlist/61057 1 x", false), "may only look"));
        // The node in the family is the node a command is for
        vector<string> w = { "database", "put", "allowlist/506318", "1", "x" };
        assert(NodeDirectory::nodeOf(w) == "506318");
    }

    // ----- Several nodes: a command goes to the node it names
    {
        auto w = [](const char* line) { 
            vector<string> v; istringstream ss(line); string t; while (ss >> t) v.push_back(t); return v; };
        assert(NodeDirectory::nodeOf(w("rpt stats 506318")) == "506318");
        assert(NodeDirectory::nodeOf(w("rpt show variables 506318")) == "506318");
        assert(NodeDirectory::nodeOf(w("rpt cmd 506318 ilink 3 2000")) == "506318");
        assert(NodeDirectory::nodeOf(w("rpt playback 506318 -h id")) == "506318");
        assert(NodeDirectory::nodeOf(w("playback -h 506318 id")) == "506318");
        assert(NodeDirectory::nodeOf(w("playback stop")) == "");
        assert(NodeDirectory::nodeOf(w("node 506318 calls")) == "506318");
        assert(NodeDirectory::nodeOf(w("calls")) == "");
        StatsCounters c1, c2;
        NodeCommands n1("506317", c1, time(nullptr)), n2("506318", c2, time(nullptr));
        n1.setVersion("one"); n2.setVersion("two");
        NodeDirectory dir;
        dir.add("506317", &n1, &c1);
        dir.add("506318", &n2, &c2);
        assert(dir.execute("core show version") == "one\n");
        assert(dir.execute("node 506318 core show version") == "two\n");
        assert(has(dir.execute("rpt stats 506318"), "NODE 506318 STATISTICS"));
        assert(has(dir.execute("rpt stats 506317"), "NODE 506317 STATISTICS"));
        assert(has(dir.execute("rpt stats 999"), "Unknown node number 999"));
        assert(has(dir.execute("node 999 calls"), "Unknown node number 999"));
        assert(has(dir.execute("rpt localnodes"), "506317\n506318\n"));
        assert(has(dir.execute("help"), "node <node> <command>"));
    }

    // ----- HubActions: work runs on the thread that calls runPending()
    {
        HubActions actions;
        atomic<bool> stop { false };
        thread::id loopId;
        thread loop([&]() {
            loopId = this_thread::get_id();
            while (!stop) {
                actions.runPending();
                this_thread::sleep_for(chrono::milliseconds(5));
            }
        });
        thread::id ranOn;
        string r = actions.run([&]() { ranOn = this_thread::get_id(); return string("done"); });
        assert(r == "done");
        assert(ranOn == loopId);
        stop = true;
        loop.join();
        // Nobody running the loop: a timeout, not a hang
        r = actions.run([]() { return string("late"); }, 100);
        assert(r.find("didn't answer") != string::npos);
        actions.runPending();
    }

    // ----- The commands
    {
        StatsCounters counters;
        const time_t now = time(nullptr);
        counters.setNodeStatus(sampleStatus(now));
        NodeCommands cmds("61057", counters, now - 100);
        cmds.setVersion("Ampersand amp-hub test");
        assert(has(cmds.execute("rpt cmd 61057 ilink 3 2000"), "isn't available") ||
            has(cmds.execute("rpt cmd 61057 ilink 3 2000"), "aren't available"));
        FakeActions fa;
        cmds.setActions(&fa, true);
        assert(cmds.execute("rpt cmd 61057 ilink 3 2000") == "ok ilink\n");
        assert(cmds.execute("rpt cmd 61057 ilink 13 iax:radio@1.2.3.4:4569/2000,NONE") == "ok ilink\n");
        assert(cmds.execute("rpt cmd 61057 ilink 6 0") == "ok ilink\n");
        assert(cmds.execute("rpt cmd 61057 ilink 6") == "ok ilink\n");
        assert(fa.log[0] == "ilink 3 2000" && fa.log[1] == "ilink 13 iax:radio@1.2.3.4:4569/2000,NONE");
        assert(fa.log[2] == "ilink 6 0" && fa.log[3] == "ilink 6 ");
        assert(has(cmds.execute("rpt cmd 999 ilink 3 2000"), "Unknown node number 999"));
        assert(has(cmds.execute("rpt cmd 61057 ilink x 2000"), "is a number"));
        assert(has(cmds.execute("rpt cmd 61057 status 12 0"), "Usage"));
        assert(cmds.execute("rpt fun 61057 *32000") == "ok fun\n");
        assert(cmds.execute("call drop 2000") == "ok drop\n");
        assert(cmds.execute("rpt call channel 2000 3") == "ok move\n");
        assert(fa.log.back() == "move 2000 3");
        assert(has(cmds.execute("call channel 2000 x"), "is a number"));
        assert(cmds.execute("links") == "the links\n");
        assert(cmds.execute("rpt links") == "the links\n");
        assert(cmds.execute("core show version") == "Ampersand amp-hub test\n");
        string up = cmds.execute("core show uptime seconds");
        assert(regex_search(up, regex("^System uptime: 10[0-9]\nLast reload: 10[0-9]\n")));
        cout << cmds.execute("core show uptime");
        string calls = cmds.execute("calls");
        cout << calls;
        assert(has(calls, "2000") && has(calls, "monitor") && has(calls, "connecting") &&
            has(calls, "10.0.0.2:4569") && has(calls, "-- 4 calls"));
        string lst = cmds.execute("rpt lstats 61057");
        cout << lst;
        assert(has(lst, "2000      10.0.0.2            0           OUT        01:02:03:000        ESTABLISHED"));
        assert(has(lst, "3000      (none)              0           OUT        00:00:02:000        CONNECTING"));
        string nodes = cmds.execute("rpt nodes 61057");
        cout << nodes;
        assert(has(nodes, "R1999, T2000, C3000, TW1AW"));
        // A user (AMI) that may only look
        const size_t before = fa.log.size();
        assert(has(cmds.execute("rpt cmd 61057 ilink 3 2000", false), "may only look"));
        assert(has(cmds.execute("call drop 2000", false), "may only look"));
        assert(fa.log.size() == before);
        assert(cmds.execute("rpt cmd 61057 ilink 3 2000", true) == "ok ilink\n");
        // A socket that anybody can write to
        cmds.setActions(&fa, false);
        assert(has(cmds.execute("rpt cmd 61057 ilink 3 2000"), "anyone can write"));
        // ... but a user that may write still can (the socket's mode is the socket's)
        assert(cmds.execute("rpt cmd 61057 ilink 3 2000", true) == "ok ilink\n");
    }

    // ----- Channel calls don't show up as links to ASL tools; the channels roster
    {
        StatsCounters counters;
        const time_t now = time(nullptr);
        auto st = sampleStatus(now);
        StatsCounters::Link tr;
        tr.name = "2000"; tr.trunk = true; tr.trunkChannel = 2; tr.ip = "10.0.0.2"; tr.connectedAt = now - 5;
        st.links.push_back(tr);
        StatsCounters::ChannelInfo ch2;
        ch2.channel = 2;
        ch2.members.push_back({ "1999", "", "" });
        ch2.members.push_back({ "3001", "506311", "W1AW" });
        st.channels.push_back(ch2);
        counters.setNodeStatus(st);
        const string x = NodeCommands::formatXStat("61057", counters.getNodeStatus(), now);
        size_t conns = 0;
        for (size_t p = x.find("Conn: "); p != string::npos; p = x.find("Conn: ", p + 1)) conns++;
        assert(conns == 4);
        assert(has(x, "Var: RPT_NUMLINKS=4"));
        assert(NodeCommands::formatSawStat("61057", counters.getNodeStatus(), now).find("Conn: 2000 1 5") != string::npos);
        NodeCommands cmds("61057", counters, now);
        string calls = cmds.execute("calls");
        cout << calls;
        assert(has(calls, "trunk ch 2") && has(calls, "-- 5 calls"));
        string chans = cmds.execute("channels");
        cout << chans;
        assert(chans == "Channel 2: 1999; other hubs: 3001 (W1AW) @506311\n");
        assert(cmds.execute("rpt channels") == chans);
    }

    // ----- AMI, the way allmon3 talks to it
    {
        StatsCounters counters;
        const time_t now = time(nullptr);
        counters.setNodeStatus(sampleStatus(now));
        NodeCommands cmds("61057", counters, now - 100);
        FakeActions fa;
        cmds.setActions(&fa, false);
        NodeDirectory dir;
        dir.add("61057", &cmds, &counters);
        AmiServer ami(log, dir);
        AmiServer::User u;
        u.name = "allmon"; u.secret = "s3cret";
        ami.addUser(u);
        AmiServer::User ro;
        ro.name = "viewer"; ro.secret = "look"; ro.write = false;
        string err;
        assert(AmiServer::parsePermit("127.0.0.1", ro, err));
        assert(AmiServer::parsePermit("192.168.1.0/24", ro, err));
        assert(AmiServer::parsePermit("::1", ro, err));
        assert(!AmiServer::parsePermit("10.0.0.0/33", ro, err));
        assert(!AmiServer::parsePermit("fe80::/64", ro, err));
        ro.anywhere = false;
        ami.addUser(ro);
        assert(AmiServer::permitted(ro, "192.168.1.77"));
        assert(AmiServer::permitted(ro, "::ffff:192.168.1.77"));
        assert(AmiServer::permitted(ro, "::1"));
        assert(!AmiServer::permitted(ro, "192.168.2.1"));

        AmiServer::Session s;
        s.peerIp = "127.0.0.1";
        // Exactly what allmon3 sends (note the space before ActionID)
        auto h = AmiServer::parse("ACTION: COMMAND\r\nCOMMAND: core show version\r\n ActionID: x1\r\n");
        assert(h["actionid"] == "x1" && h["command"] == "core show version");
        string r = ami.handle(s, h);
        assert(r == "Response: Error\r\nActionID: x1\r\nMessage: Permission denied\r\n\r\n");
        r = ami.handle(s, AmiServer::parse("ACTION: LOGIN\r\nUSERNAME: allmon\r\nSECRET: s3cret\r\nEVENTS: 0\r\n ActionID: a\r\n"));
        cout << r;
        assert(regex_search(r, regex("^Response: Success\r\n")));
        assert(s.loggedIn && r.size() >= 4 && r.substr(r.size() - 4) == "\r\n\r\n");

        r = ami.handle(s, AmiServer::parse("ACTION: RptStatus\r\nCOMMAND: XStat\r\nNODE: 61057\r\n ActionID: b\r\n"));
        cout << r;
        assert(regex_search(r, regex("^Response: Success\r\nActionID: b\r\nNode: 61057\r\n")));
        assert(has(r, "Conn: 2000      10.0.0.2            0           OUT        01:02:03            ESTABLISHED         \r\n"));
        assert(has(r, "LinkedNodes: R1999, T2000, C3000, TW1AW\r\n"));
        assert(has(r, "Var: RPT_RXKEYED=1\r\n"));
        assert(r.substr(r.size() - 4) == "\r\n\r\n" && r.find("\r\n\r\n") == r.size() - 4);
        // Parsed the way allmon3 does
        {
            int conns = 0;
            regex split("[\n\r]+");
            for (sregex_token_iterator it(r.begin(), r.end(), split, -1), e; it != e; ++it) {
                string l = *it;
                if (l.rfind("Conn", 0) != 0)
                    continue;
                l = l.substr(6);
                // rsplit(maxsplit=6): 6 fields with an IP, 5 without
                vector<string> f;
                istringstream ss(l);
                string t;
                while (ss >> t) f.push_back(t);
                assert(f.size() == 6);
                conns++;
            }
            assert(conns == 4);
        }

        r = ami.handle(s, AmiServer::parse("ACTION: RptStatus\r\nCOMMAND: SawStat\r\nNODE: 61057\r\n ActionID: c\r\n"));
        cout << r;
        assert(has(r, "Conn: 2000 1 5 9\r\n") && has(r, "Conn: 1999 0 40 30\r\n") &&
            has(r, "Conn: W1AW 0 -1 -1\r\n"));
        assert(r.find("3000") == string::npos);

        r = ami.handle(s, AmiServer::parse("ACTION: RptStatus\r\nCOMMAND: XStat\r\nNODE: 1\r\n"));
        assert(r == "Response: Error\r\nMessage: RptStatus unknown or missing node\r\n\r\n");

        r = ami.handle(s, AmiServer::parse("ACTION: COMMAND\r\nCOMMAND: core show uptime seconds\r\n ActionID: d\r\n"));
        cout << r;
        assert(regex_search(r, regex("Output: System uptime: [0-9]+\r\nOutput: Last reload: [0-9]+\r\n\r\n$")));
        r = ami.handle(s, AmiServer::parse("ACTION: COMMAND\r\nCOMMAND: rpt cmd 61057 ilink 3 2000\r\n"));
        assert(has(r, "Response: Success") && has(r, "Output: ok ilink"));
        assert(fa.log.back() == "ilink 3 2000");
        r = ami.handle(s, AmiServer::parse("ACTION: COMMAND\r\nCOMMAND: bogus\r\n"));
        cout << r;
        assert(regex_search(r, regex("^Response: Error\r\n")) && has(r, "Output: No such command"));
        r = ami.handle(s, AmiServer::parse("Action: Ping\r\n"));
        assert(has(r, "Ping: Pong"));
        r = ami.handle(s, AmiServer::parse("Action: Originate\r\n"));
        assert(has(r, "Invalid/unknown command"));
        r = ami.handle(s, AmiServer::parse("ACTION: Logoff\r\n"));
        assert(has(r, "Response: Goodbye") && s.close);

        // The read-only user, from a permitted and a refused address
        AmiServer::Session s2;
        s2.peerIp = "10.9.9.9";
        r = ami.handle(s2, AmiServer::parse("Action: Login\r\nUsername: viewer\r\nSecret: look\r\n"));
        assert(has(r, "Authentication failed") && s2.close && !s2.loggedIn);
        AmiServer::Session s3;
        s3.peerIp = "192.168.1.5";
        r = ami.handle(s3, AmiServer::parse("Action: Login\r\nUsername: viewer\r\nSecret: look\r\n"));
        assert(s3.loggedIn);
        const size_t before = fa.log.size();
        r = ami.handle(s3, AmiServer::parse("ACTION: COMMAND\r\nCOMMAND: rpt cmd 61057 ilink 1 2000\r\n"));
        assert(has(r, "may only look"));
        assert(fa.log.size() == before);
        r = ami.handle(s3, AmiServer::parse("ACTION: COMMAND\r\nCOMMAND: rpt stats 61057\r\n"));
        assert(has(r, "Output: ************************ NODE 61057 STATISTICS"));
        // A wrong secret
        AmiServer::Session s4;
        r = ami.handle(s4, AmiServer::parse("Action: Login\r\nUsername: allmon\r\nSecret: nope\r\n"));
        assert(has(r, "Authentication failed") && s4.close);

        // The users file
        const string path = DIR + "/ami.json";
        write(path, R"({"users": [{"username": "a", "secret": "b", "permit": ["127.0.0.1"], "write": false}]})");
        assert(ami.loadUsers(path, err));
        write(path, R"({"users": [{"username": "a"}]})");
        assert(!ami.loadUsers(path, err));
        cout << "Rejected: " << err << endl;
        write(path, R"({"users": [{"username": "a", "secret": "b", "permit": ["nope"]}]})");
        assert(!ami.loadUsers(path, err));
        cout << "Rejected: " << err << endl;
    }

    // ----- NoiseBook: who sent noise, and who is blocked for it
    {
        const uint64_t MIN = 60 * 1000, T = 1000 * MIN;
        NoiseBook b;
        b.setForgetMs(60 * MIN);
        assert(has(b.command({}, true, T), "No node has sent noise lately"));
        assert(b.heard("W1aw", T).strikes == 1);
        // (whatever the case, and up to an hour after the last one)
        b.setBehind("W1AW", 5);
        b.setBehind("W1AW", 3);
        assert(b.heard("W1AW", T + 60 * MIN).strikes == 2);
        assert(b.heard("w1aw", T + 120 * MIN).behind == 5);
        assert(b.heard("2000", T + 120 * MIN).strikes == 1);
        NoiseBook::Entry e = b.heard("W1AW", T + 181 * MIN);
        assert(e.strikes == 1 && e.behind == 0);
        // A block ends by itself, and the noise is still counted after a short one
        const uint64_t N = T + 181 * MIN;
        assert(b.blockedMs("W1AW", N) == 0);
        b.block("W1AW", N + 10 * MIN);
        assert(b.blockedMs("w1aw", N) == 10 * MIN && b.blockedMs("2000", N) == 0);
        assert(b.command({}, false, N + MIN) == "W1AW: noise 1 time, the last 1 minute ago, blocked for 9 minutes more\n");
        assert(b.blockedMs("W1AW", N + 10 * MIN) == 0);
        assert(b.heard("W1AW", N + 11 * MIN).strikes == 2);
        // A block that is longer than the noise is remembered
        b.block("W1AW", N + 200 * MIN);
        assert(b.all(N + 100 * MIN).size() == 1 && b.blockedMs("W1AW", N + 100 * MIN) == 100 * MIN);
        assert(b.heard("W1AW", N + 201 * MIN).strikes == 1);
        // Unblocking
        b.block("W1AW", N + 300 * MIN);
        assert(has(b.command({ "unblock", "w1aw" }, false, N), "can't be changed"));
        assert(b.blockedMs("W1AW", N + 201 * MIN) > 0);
        assert(has(b.command({ "unblock", "w1aw" }, true, N), "it may connect"));
        assert(b.blockedMs("W1AW", N + 201 * MIN) == 0);
        assert(has(b.command({ "unblock", "w1aw" }, true, N), "isn't blocked"));
        assert(has(b.command({ "what" }, true, N), "Usage"));
        b.heard("1", N); b.heard("2", N);
        assert(has(b.command({ "unblock", "all" }, true, N), "for 2 node(s)"));
        assert(b.all(N).empty());
        assert(NoiseBook::minutes(0) == "0 minutes" && NoiseBook::minutes(1) == "1 minute" && 
            NoiseBook::minutes(61 * 1000) == "2 minutes");
    }

    cout << "All hub control tests passed" << endl;
    return 0;
}
