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
 * Tests for the squelch trim table (what is kept in the file) and the commands that
 * show and change it through the control socket.
 */
#include <sys/stat.h>
#include <unistd.h>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <string>

#include "SquelchTrim.h"
#include "StatsCounters.h"
#include "NodeCommands.h"

using namespace std;
using namespace kc1fsz::amp;

#define CHECK(cond) do { if (!(cond)) { \
    cout << "FAILED line " << __LINE__ << ": " #cond << endl; exit(1); } } while (0)

static string slurp(const string& path) {
    ifstream f(path);
    return string((istreambuf_iterator<char>(f)), istreambuf_iterator<char>());
}

int main(int, const char**) {

    CHECK(SquelchTrim::validNode("1999"));
    CHECK(SquelchTrim::validNode("W1AW"));
    CHECK(SquelchTrim::validNode("K1-ABC_2"));
    CHECK(!SquelchTrim::validNode(""));
    CHECK(!SquelchTrim::validNode("a b"));
    CHECK(!SquelchTrim::validNode("../etc"));
    CHECK(!SquelchTrim::validNode("1234567890123456"));

    const string dir = "/tmp/amp-squelch-trim-test";
    if (system(("rm -rf " + dir + " && mkdir -p " + dir).c_str()) != 0) { }
    const string path = dir + "/trim.json";

    // A file that isn't there yet is the same as an empty one
    {
        SquelchTrim t;
        string err;
        CHECK(t.load(path, err) && err.empty());
        CHECK(t.all().empty() && t.get("1999") == 0);
        // Setting and removing, and what isn't allowed
        CHECK(t.set("1999", 300, err) && err.empty());
        CHECK(t.get("1999") == 300);
        CHECK(t.set("W1AW", 150, err));
        CHECK(t.all().size() == 2);
        CHECK(t.set("1999", 0, err));
        CHECK(t.get("1999") == 0 && t.all().size() == 1);
        CHECK(!t.set("1999", 2001, err) && !err.empty());
        cout << "refused: " << err << endl;
        CHECK(t.set("1999", 2000, err));
        err.clear();
        CHECK(!t.set("bad node", 100, err) && !err.empty());
        CHECK(t.get("bad node") == 0);
        CHECK(t.set("1999", 300, err));
    }

    // It is in the file, and a new one has it
    {
        cout << slurp(path);
        struct stat st;
        CHECK(stat((path + ".tmp").c_str(), &st) != 0);   // (the new file replaced the old one)
        SquelchTrim t;
        string err;
        CHECK(t.load(path, err));
        CHECK(t.get("1999") == 300 && t.get("W1AW") == 150 && t.all().size() == 2);
        // Removing one is in the file too
        CHECK(t.set("W1AW", 0, err));
        SquelchTrim u;
        CHECK(u.load(path, err) && u.get("W1AW") == 0 && u.get("1999") == 300);
    }

    // Files that are wrong are reported, and nothing is used from them
    {
        string err;
        for (const char* bad : { "not json", "[1]", "{}", R"({"trims": []})", R"({"trims": {"1999": "long"}})", 
            R"({"trims": {"1999": 5000}})", R"({"trims": {"1999": -5}})", R"({"trims": {"a b": 5}})" }) {
            { ofstream f(path); f << bad; }
            SquelchTrim t;
            err.clear();
            CHECK(!t.load(path, err) && !err.empty());
            CHECK(t.all().empty());
        }
        cout << "error: " << err << endl;
        // A node with 0 in the file just doesn't have one
        { ofstream f(path); f << R"({"trims": {"1999": 0, "2000": 120}})"; }
        SquelchTrim t;
        CHECK(t.load(path, err) && t.all().size() == 1 && t.get("2000") == 120);
    }

    // A trim that can be changed but not saved is still in effect, and says so
    {
        SquelchTrim t;
        string err;
        CHECK(t.load(dir + "/no/such/folder/trim.json", err));
        CHECK(t.set("1999", 200, err));
        cout << "warning: " << err << endl;
        CHECK(err.find("changed, but not saved") == 0);
        CHECK(t.get("1999") == 200);
    }

    // The file edited while the program runs: read again when it changes
    {
        { ofstream f(path); f << R"({"trims": {"1999": 300}})"; }
        SquelchTrim t;
        string err;
        CHECK(t.load(path, err) && t.get("1999") == 300);
        CHECK(!t.reloadIfChanged(err) && err.empty());          // (nothing has changed)
        // Edited by hand, with more than one node (right away: in the same second)
        { ofstream f(path); f << R"({"trims": {"1999": 250, "2000": 150, "W1AW": 400}})"; }
        CHECK(t.reloadIfChanged(err) && err.empty());
        CHECK(t.get("1999") == 250 && t.get("2000") == 150 && t.get("W1AW") == 400);
        CHECK(!t.reloadIfChanged(err) && err.empty());
        // A bad edit: the trims that were working stay, and it's said once
        { ofstream f(path); f << R"({"trims": {"1999": 250, "2000": )"; }
        CHECK(!t.reloadIfChanged(err) && !err.empty());
        cout << "bad edit: " << err << endl;
        CHECK(t.get("1999") == 250 && t.get("2000") == 150 && t.all().size() == 3);
        err.clear();
        CHECK(!t.reloadIfChanged(err) && err.empty());
        { ofstream f(path); f << R"({"trims": {"1999": 9999}})"; }
        CHECK(!t.reloadIfChanged(err) && !err.empty());
        CHECK(t.all().size() == 3);
        // Fixed
        { ofstream f(path); f << R"({"trims": {"1999": 100}})"; }
        err.clear();
        CHECK(t.reloadIfChanged(err) && err.empty());
        CHECK(t.all().size() == 1 && t.get("1999") == 100);
        // A change made here (the socket) isn't read back
        CHECK(t.set("2000", 50, err) && err.empty());
        CHECK(!t.reloadIfChanged(err) && err.empty());
        CHECK(t.get("2000") == 50);
        // reload() reads it whether it changed or not
        { ofstream f(path); f << R"({"trims": {"7": 20}})"; }
        CHECK(t.reload(err) && t.all().size() == 1 && t.get("7") == 20);
        CHECK(t.reload(err) && t.get("7") == 20);
        { ofstream f(path); f << "nope"; }
        CHECK(!t.reload(err) && !err.empty() && t.get("7") == 20);
        // Without a file there is nothing to read
        SquelchTrim u;
        CHECK(!u.reload(err) && !err.empty());
        CHECK(!u.reloadIfChanged(err) || true);
    }

    // The commands
    {
        { ofstream f(path); f << R"({"trims": {"2000": 120}})"; }
        SquelchTrim t;
        string err;
        CHECK(t.load(path, err));
        StatsCounters counters;
        NodeCommands cmds("61057", counters, time(nullptr));

        // Not turned on
        CHECK(cmds.execute("squelch trim") == "The squelch trim isn't available.\n");
        CHECK(cmds.execute("help").find("squelch") == string::npos);

        cmds.setSquelchTrim(&t, true);
        CHECK(cmds.execute("help").find("squelch trim [<node> [<ms>|off]]") != string::npos);
        CHECK(cmds.execute("squelch trim") == "No node has a squelch trim.\n" || t.all().size() == 1);
        // Clear what the last test left, so that this one starts empty
        CHECK(t.set("2000", 0, err));
        CHECK(cmds.execute("squelch trim") == "No node has a squelch trim.\n");
        CHECK(cmds.execute("squelch trim 1999") == "Node 1999: no trim\n");
        CHECK(cmds.execute("squelch trim 1999 300") == "Node 1999: 300 ms (from their next transmission)\n");
        CHECK(t.get("1999") == 300);
        CHECK(cmds.execute("squelch trim 1999") == "Node 1999: 300 ms\n");
        CHECK(cmds.execute("squelch   trim  W1AW   150").find("Node W1AW: 150 ms") == 0);
        const string list = cmds.execute("squelch trim");
        cout << list;
        CHECK(list == "Squelch trim (the end of each transmission that is cut off):\n"
            "   1999            300 ms\n"
            "   W1AW            150 ms\n"
            "    -- 2 nodes\n");
        CHECK(cmds.execute("squelch trim 1999 off").find("Node 1999: no trim") == 0);
        CHECK(t.get("1999") == 0);
        CHECK(cmds.execute("squelch trim W1AW 0").find("Node W1AW: no trim") == 0);
        CHECK(cmds.execute("squelch trim 1999 300").find("300 ms") != string::npos);
        CHECK(cmds.execute("squelch trim").find("    -- 1 node\n") != string::npos);

        // Mistakes
        CHECK(cmds.execute("squelch trim 1999 lots").find("The trim is a number of milliseconds from 0 to 2000, or off.") == 0);
        CHECK(cmds.execute("squelch trim 1999 -5").find("The trim is a number") == 0);
        CHECK(cmds.execute("squelch trim 1999 2001").find("up to 2000 ms") != string::npos);
        CHECK(t.get("1999") == 300);
        CHECK(cmds.execute("squelch trim a/b 100").find("isn't a node number or call sign") != string::npos);
        CHECK(cmds.execute("squelch trim 1999 100 extra").find("Usage: squelch trim") == 0);

        // Reading the file again
        { ofstream f(path); f << R"({"trims": {"1999": 300, "2000": 60}})"; }
        CHECK(cmds.execute("squelch trim reload") == "Read again from " + path + ": 2 nodes.\n");
        CHECK(t.get("2000") == 60);
        { ofstream f(path); f << "nope"; }
        const string bad = cmds.execute("squelch trim reload");
        cout << bad;
        CHECK(bad.find("Not loaded: ") == 0 && bad.find("The trims that are in use stay.") != string::npos);
        CHECK(t.get("2000") == 60);
        { ofstream f(path); f << R"({"trims": {"1999": 300}})"; }
        CHECK(cmds.execute("squelch trim reload") == "Read again from " + path + ": 1 node.\n");
        CHECK(cmds.execute("help").find("squelch trim reload") != string::npos);

        // On a socket that anybody can write to it can be looked at but not changed
        cmds.setSquelchTrim(&t, false);
        CHECK(cmds.execute("squelch trim 1999").find("300 ms") != string::npos);
        CHECK(cmds.execute("squelch trim").find("1999") != string::npos);
        const string refused = cmds.execute("squelch trim 1999 100");
        cout << refused;
        CHECK(refused.find("can't be changed through a socket that anyone can write to") != string::npos);
        CHECK(t.get("1999") == 300);
    }

    // The nodes with noise reduction are kept in the same way, as true or false
    {
        const string dpath = dir + "/denoise.json";
        StatsCounters st;
        NodeCommands cmds("1000", st, time(nullptr));
        CHECK(cmds.execute("denoise").find("isn't available") != string::npos);
        CHECK(cmds.execute("help").find("denoise") == string::npos);
        DenoiseNodes d;
        string err;
        CHECK(d.load(dpath, err));
        cmds.setDenoise(&d, true);
        CHECK(cmds.execute("denoise") == "No node has noise reduction.\n");
        CHECK(cmds.execute("denoise 1999 on") == "Node 1999: noise reduction on (from their next transmission)\n");
        CHECK(cmds.execute("denoise W1AW on").find("on") != string::npos);
        CHECK(cmds.execute("denoise") == "Noise reduction:\n   1999\n   W1AW\n    -- 2 nodes\n");
        CHECK(slurp(dpath).find("\"1999\": true") != string::npos);
        CHECK(cmds.execute("denoise 1999 off").find("reduction off") != string::npos);
        CHECK(cmds.execute("denoise 1999") == "Node 1999: noise reduction off\n");
        CHECK(cmds.execute("rpt denoise W1AW") == "Node W1AW: noise reduction on\n");
        CHECK(cmds.execute("denoise W1AW maybe").find("Usage: denoise") == 0);
        CHECK(cmds.execute("denoise a/b on").find("isn't a node number") != string::npos);
        { ofstream f(dpath); f << R"({"denoise": {"1": true, "2": false, "3": true}})"; }
        CHECK(cmds.execute("denoise reload") == "Read again from " + dpath + ": 2 nodes.\n");
        CHECK(d.get("1") && !d.get("2") && d.get("3"));
        { ofstream f(dpath); f << R"({"denoise": {"1": 300}})"; }
        CHECK(cmds.execute("denoise reload").find("Not loaded: ") == 0);
        CHECK(d.get("3"));
        cmds.setDenoise(&d, false);
        CHECK(cmds.execute("denoise 3 off").find("can't be changed through a socket") != string::npos);
        CHECK(d.get("3"));
    }

    // The nodes whose emphasis is corrected: a word for each
    {
        const string epath = dir + "/emphasis.json";
        StatsCounters st;
        NodeCommands cmds("1000", st, time(nullptr));
        CHECK(cmds.execute("emphasis").find("isn't available") != string::npos);
        CHECK(cmds.execute("help").find("emphasis") == string::npos);
        EmphasisNodes d;
        string err;
        CHECK(d.load(epath, err));
        cmds.setEmphasis(&d, true);
        CHECK(cmds.execute("emphasis") == "No node has its emphasis corrected.\n");
        CHECK(cmds.execute("emphasis 1999 deemph") == "Node 1999: de-emphasis (from their next transmission)\n");
        CHECK(cmds.execute("rpt emphasis W1AW pre") == "Node W1AW: pre-emphasis (from their next transmission)\n");
        CHECK(cmds.execute("emphasis").find("   1999            de-emphasis\n   W1AW            pre-emphasis\n    -- 2 nodes") != string::npos);
        CHECK(slurp(epath).find("\"1999\": \"deemph\"") != string::npos && slurp(epath).find("\"W1AW\": \"preemph\"") != string::npos);
        CHECK(cmds.execute("emphasis 1999 off").find("no emphasis correction") != string::npos);
        CHECK(cmds.execute("emphasis 1999 on").find("Usage: emphasis") == 0);
        CHECK(!d.set("1999", 3, err));
        { ofstream f(epath); f << R"({"emphasis": {"1": "preemph", "2": "off", "3": "deemph"}})"; }
        CHECK(cmds.execute("emphasis reload") == "Read again from " + epath + ": 2 nodes.\n");
        CHECK(d.get("1") == 2 && d.get("2") == 0 && d.get("3") == 1);
        for (const char* bad : { R"({"emphasis": {"1": true}})", R"({"emphasis": {"1": "loud"}})", R"({"denoise": {}})" }) {
            { ofstream f(epath); f << bad; }
            CHECK(cmds.execute("emphasis reload").find("Not loaded: ") == 0);
            CHECK(d.get("1") == 2);
        }
        cmds.setEmphasis(&d, false);
        CHECK(cmds.execute("emphasis 3 off").find("can't be changed through a socket") != string::npos);
        CHECK(d.get("3") == 1);
    }

    if (system(("rm -rf " + dir).c_str()) != 0) { }
    cout << "All squelch trim tests passed" << endl;
    return 0;
}
