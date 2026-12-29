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
 * Tests for the local commands (rpt show variables, rpt stats) and the 
 * socket that carries them.
 */
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <string>

#include "kc1fsz-tools/linux/MTLog.h"

#include "StatsCounters.h"
#include "NodeCommands.h"
#include "NodeControl.h"
#include "LinkList.h"

using namespace std;
using namespace kc1fsz;
using namespace kc1fsz::amp;

#define CHECK(cond) do { if (!(cond)) { \
    cout << "FAILED line " << __LINE__ << ": " #cond << endl; exit(1); } } while (0)

static string ask(const string& path, const string& line) {
    const int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    struct sockaddr_un a;
    memset(&a, 0, sizeof(a));
    a.sun_family = AF_UNIX;
    strcpy(a.sun_path, path.c_str());
    if (connect(fd, (struct sockaddr*)&a, sizeof(a)) < 0)
        return "CONNECT FAILED";
    const string l = line + "\n";
    write(fd, l.data(), l.size());
    shutdown(fd, SHUT_WR);
    string r;
    char b[512];
    ssize_t n;
    while ((n = read(fd, b, sizeof(b))) > 0)
        r.append(b, n);
    close(fd);
    return r;
}

static void loops() {
    auto find = [](const vector<LoopLink>& l) {
        string r;
        for (const Loop& p : findLoops(l))
            r += l[p.a].node + "-" + l[p.b].node + " via " + p.via + ";";
        return r;
    };
    // No loop: networks with nothing in common, and nodes that say nothing
    CHECK(find({ { "2001", "T5001,T5002" }, { "2002", "T6001" }, { "2003", "" } }) == "");
    // The two are linked to each other as well
    CHECK(find({ { "2001", "T2002" }, { "2002", "T2001" } }) == "2001-2002 via 2001;");
    // The lists go round the loop, so 2003 and what is behind it (7001) are in 
    // them, but it isn't in the loop
    CHECK(find({ { "2001", "T2002,T2003,T7001" }, { "2002", "T2001,T2003,T7001" }, { "2003", "T7001" } }) == 
        "2001-2002 via 2001;");
    // Through a node that doesn't say what it is linked to
    CHECK(find({ { "2001", "T5001" }, { "2002", "T5001" } }) == "2001-2002 via 5001;");
    // An old list: 2002 was behind 2001 a moment ago
    CHECK(find({ { "2001", "T2002" }, { "2002", "" } }) == "");
    // Monitored or connecting, private numbers and app users don't make a loop
    CHECK(find({ { "2001", "R5001,C5002,T1999,TN2DYI" }, { "2002", "T5001,T5002,T1999,TN2DYI" } }) == "");
    // Three links that all lead to each other
    CHECK(find({ { "2001", "T2002,T2003" }, { "2002", "T2001,T2003" }, { "2003", "T2001,T2002" } }) == 
        "2001-2002 via 2001;2001-2003 via 2001;2002-2003 via 2002;");
}

int main(int, const char**) {

    loops();

    StatsCounters c;
    NodeCommands cmds("61057", c, time(nullptr) - 3725);

    // Nothing connected: ALINKS is empty and LINKS is 0, like app_rpt
    {
        const string r = cmds.execute("rpt show variables 61057");
        cout << r;
        CHECK(r == "Variable listing for node 61057:\n"
            "   RPT_ETXKEYED=0\n"
            "   RPT_NUMLINKS=0\n"
            "   RPT_LINKS=0\n"
            "   RPT_NUMALINKS=0\n"
            "   RPT_ALINKS=\n"
            "   RPT_AUTOPATCHUP=0\n"
            "   RPT_RXKEYED=0\n"
            "   RPT_TXKEYED=0\n"
            "    -- 8 variables\n");
    }

    // Two connections, one of them transmitting to us, and we are sending
    {
        StatsCounters::NodeStatus s;
        s.rxKeyed = true;
        s.txKeyed = true;
        StatsCounters::Link a, b;
        a.name = "2000"; a.keyed = true;
        b.name = "1999"; b.keyed = false;
        s.links = { a, b };
        c.setNodeStatus(s);
        const string r = cmds.execute("rpt  show   variables 61057");
        cout << r;
        CHECK(r.find("   RPT_NUMLINKS=2\n") != string::npos);
        CHECK(r.find("   RPT_LINKS=2,T2000,T1999\n") != string::npos);
        CHECK(r.find("   RPT_NUMALINKS=2\n") != string::npos);
        CHECK(r.find("   RPT_ALINKS=2,2000TK,1999TU\n") != string::npos);
        CHECK(r.find("   RPT_RXKEYED=1\n") != string::npos);
        CHECK(r.find("   RPT_TXKEYED=1\n") != string::npos);
    }

    // One that never shows as transmitting to ASL's tools (the hub's own "calls" still says so)
    {
        const time_t now = time(nullptr);
        StatsCounters::NodeStatus s;
        s.rxKeyed = true;
        StatsCounters::Link a, b;
        a.name = "2000"; a.keyed = true; a.keyAt = now - 5; a.unkeyAt = now - 9; a.hideKeyed = true;
        b.name = "1999"; b.keyed = true; b.keyAt = now - 5; b.unkeyAt = now - 9;
        s.links = { a, b };
        const string saw = NodeCommands::formatSawStat("61057", s, now);
        CHECK(saw.find("Conn: 2000 0 -1 -1\n") != string::npos);
        CHECK(saw.find("Conn: 1999 1 5 9\n") != string::npos);
        const string x = NodeCommands::formatXStat("61057", s, now);
        CHECK(x.find("Conn: 2000 ") != string::npos);
        CHECK(x.find("RPT_ALINKS=2,2000TU,1999TK\n") != string::npos);
        CHECK(x.find("RPT_RXKEYED=1\n") != string::npos);
        const string calls = NodeCommands::formatCalls(s, now);
        const size_t at = calls.find("\n2000 ");
        CHECK(at != string::npos && calls.substr(at + 1, calls.find('\n', at + 1) - at).find(" yes ") != string::npos);
    }

    // LINKS has the nodes behind the links as well (each once), ALINKS doesn't
    {
        StatsCounters::NodeStatus s;
        StatsCounters::Link a, b;
        a.name = "2000"; a.report = "T3000,T3001";
        b.name = "2001"; b.report = "T3000,R3002"; b.mode = 'R';
        s.links = { a, b };
        StatsCounters d;
        d.setNodeStatus(s);
        const string r = NodeCommands("61057", d, time(nullptr)).execute("rpt show variables 61057");
        CHECK(r.find("   RPT_NUMLINKS=5\n") != string::npos);
        CHECK(r.find("   RPT_LINKS=5,T2000,R2001,T3000,T3001,R3002\n") != string::npos);
        CHECK(r.find("   RPT_NUMALINKS=2\n") != string::npos);
        CHECK(r.find("   RPT_ALINKS=2,2000TU,2001RU\n") != string::npos);
    }

    // A program that only learns its node number from its configuration
    {
        StatsCounters d;
        NodeCommands late("", d, time(nullptr));
        CHECK(late.execute("rpt show variables 777") == "Unknown node number 777.\n");
        d.setNodeNumber("777");
        CHECK(late.execute("rpt show variables 777").starts_with("Variable listing for node 777:"));
        CHECK(late.execute("rpt stats 777").find("NODE 777 STATISTICS") != string::npos);
    }

    // Mistakes
    CHECK(cmds.execute("rpt show variables 99999") == "Unknown node number 99999.\n");
    CHECK(cmds.execute("rpt show variables").starts_with("Usage: rpt show variables <nodename>"));
    CHECK(cmds.execute("rpt show variables 61057 extra").starts_with("Usage:"));
    CHECK(cmds.execute("rpt stats 1").starts_with("Unknown node number 1."));
    CHECK(cmds.execute("rpt stats").starts_with("Usage: rpt stats"));
    CHECK(cmds.execute("frobnicate").starts_with("No such command 'frobnicate'"));
    CHECK(cmds.execute("").empty());
    CHECK(cmds.execute("help").find("rpt show variables") != string::npos);

    // Stats
    {
        c.keyup(1000);
        c.addTxMs(3723500);
        c.unkey(1010, 3723500);
        c.addExecdCommand("*70");
        c.addTimeout();
        const string r = cmds.execute("rpt stats 61057");
        cout << r;
        CHECK(r.starts_with("************************ NODE 61057 STATISTICS *************************\n\n"));
        CHECK(r.find("Signal on input..................................: YES\n") != string::npos);
        CHECK(r.find("Keyups since system initialization...............: 1\n") != string::npos);
        CHECK(r.find("Keyups today.....................................: 1\n") != string::npos);
        CHECK(r.find("TX time since system initialization..............: 01:02:03:500\n") != string::npos);
        CHECK(r.find("Time outs since system initialization............: 1\n") != string::npos);
        CHECK(r.find("DTMF commands since system initialization........: 1\n") != string::npos);
        CHECK(r.find("Last DTMF command executed.......................: *70\n") != string::npos);
        CHECK(r.find("Uptime...........................................: 01:02:05\n") != string::npos ||
              r.find("Uptime...........................................: 01:02:06\n") != string::npos);
        CHECK(r.find("Nodes currently connected to us..................: 2000, 1999\n") != string::npos);
        CHECK(r.ends_with("User functions...................................: ENABLED\n\n"));
    }
    // Five nodes wrap after four, like app_rpt
    {
        StatsCounters::NodeStatus s;
        for (const char* n : { "1", "2", "3", "4", "5" }) {
            StatsCounters::Link l; l.name = n; s.links.push_back(l);
        }
        const string r = NodeCommands::formatStats("7", s, c.snapshot(2000), "", 5);
        CHECK(r.find(": 1, 2, 3, 4\n                                                 : 5\n") != string::npos);
        CHECK(r.find("Last DTMF command executed.......................: N/A\n") != string::npos);
    }

    // Today's counters start over when the day changes, the totals don't
    {
        StatsCounters d;
        d.rollDay(2026100);
        d.keyup(1); d.addTxMs(5000); d.unkey(2, 5000);
        d.rollDay(2026100);
        CHECK(d.snapshot(3).dailyKeyups == 1);
        d.rollDay(2026101);
        auto s = d.snapshot(3);
        CHECK(s.dailyKeyups == 0 && s.dailyTxMs == 0 && s.totalKeyups == 1 && s.totalTxMs == 5000);
    }

    // The socket
    MTLog log;
    {
        const string path = "/tmp/amp-node-commands-test.sock";
        unlink(path.c_str());
        // A socket left behind by a program that was killed is replaced
        {
            const int fd = socket(AF_UNIX, SOCK_STREAM, 0);
            struct sockaddr_un a;
            memset(&a, 0, sizeof(a));
            a.sun_family = AF_UNIX;
            strcpy(a.sun_path, path.c_str());
            CHECK(::bind(fd, (struct sockaddr*)&a, sizeof(a)) == 0);
            close(fd);
            struct stat st0;
            CHECK(stat(path.c_str(), &st0) == 0);
        }
        NodeControl control(log, "61057", c);
        CHECK(control.start(path, 0660));
        const string r = ask(path, "rpt show variables 61057");
        CHECK(r.starts_with("Variable listing for node 61057:\n"));
        CHECK(ask(path, "rpt stats 61057").find("NODE 61057 STATISTICS") != string::npos);
        // A client that sends nothing but closes gets nothing and doesn't hurt anything
        CHECK(ask(path, "") == "");
        struct stat st;
        CHECK(stat(path.c_str(), &st) == 0 && S_ISSOCK(st.st_mode));
        CHECK((st.st_mode & 0777) == 0660);
        control.stop();
        CHECK(stat(path.c_str(), &st) != 0);
    }
    // Won't replace something that isn't a socket, and says so
    {
        const string path = "/tmp/amp-node-commands-test.txt";
        { ofstream f(path); f << "keep me"; }
        ControlServer s(log, path, 0600, [](const string&) { return string(); });
        string err;
        CHECK(!s.start(err));
        cout << "expected: " << err << endl;
        ifstream f(path);
        string content;
        getline(f, content);
        CHECK(content == "keep me");
        unlink(path.c_str());
    }
    // A directory that isn't there is reported, not fatal
    {
        NodeControl control(log, "61057", c);
        CHECK(!control.start("/nonexistent-dir/control.sock", 0660));
    }

    cout << "All node command tests passed" << endl;
    return 0;
}
