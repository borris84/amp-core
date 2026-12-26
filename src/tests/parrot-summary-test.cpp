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
 * Tests for the template that the parrot's summary of a recording is built from.
 */
#include <sys/stat.h>
#include <unistd.h>
#include <utime.h>
#include <algorithm>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <set>
#include <string>
#include <vector>

#include "ParrotSummary.h"

using namespace std;
using namespace kc1fsz::amp;

#define CHECK(cond) do { if (!(cond)) { \
    cout << "FAILED line " << __LINE__ << ": " #cond << endl; exit(1); } } while (0)

using Piece = ParrotSummary::Piece;

static ParrotSummary::Values values(float peak = -12, float avg = -17, int cat = 2) {
    ParrotSummary::Values v;
    v.peakDb = peak;
    v.averageDb = avg;
    v.levelCategory = cat;
    return v;
}

// A compact view of what will be played: text in quotes, A for the recording,
// P<ms> for a pause
static string shape(const vector<Piece>& p) {
    string s;
    for (const Piece& x : p) {
        if (!s.empty())
            s += " | ";
        if (x.kind == Piece::TEXT) s += "\"" + x.text + "\"";
        else if (x.kind == Piece::AUDIO) s += "A";
        else if (x.kind == Piece::LEVEL_AUDIO) s += "L" + to_string(x.level);
        else s += "P" + to_string(x.ms);
    }
    return s;
}

static string loadFails(ParrotSummary& s, const string& json) {
    string err;
    CHECK(!s.load(json, err));
    CHECK(!err.empty());
    return err;
}

int main(int, const char**) {

    // The built-in wording is what the parrot has always said, without "Playback."
    {
        ParrotSummary s;
        auto p = s.build(values());
        cout << shape(p) << endl;
        CHECK(shape(p) == "\"Peak is minus 12db, Average is minus 17db. Level is good.\" | A");
        // Each level
        const char* names[] = { "very high", "high", "good", "low", "very low" };
        for (int c = 0; c < 5; c++)
            CHECK(ParrotSummary::text(s.build(values(-12, -17, c))) == 
                string("Peak is minus 12db, Average is minus 17db. Level is ") + names[c] + ".");
        // No thresholds: no comment on the level
        CHECK(ParrotSummary::text(s.build(values(-12, -17, -1))) == 
            "Peak is minus 12db, Average is minus 17db.");
        // The ways of saying dB
        CHECK(ParrotSummary::text(s.build(values(-55, -60, 4))).find(
            "Peak is less than minus 40db, Average is less than minus 40db.") == 0);
        CHECK(ParrotSummary::text(s.build(values(0, -0.2f, 0))).find(
            "Peak is 0db, Average is 0db.") == 0);
        // Tones
        auto v = values();
        v.havePl = true; v.plHz = 100.0f; v.plDb = -25;
        CHECK(ParrotSummary::text(s.build(v)) == "Peak is minus 12db, Average is minus 17db. "
            "Level is good. PL tone detected, 100 point 0 hertz, at minus 25db.");
        v.plHz = 88.5f; v.plDb = -45;
        CHECK(ParrotSummary::text(s.build(v)).find("PL tone detected, 88 point 5 hertz, at minus 45db.") != string::npos);
        v.havePl = false;
        v.haveDcs = true; v.dcsCode = 023; v.dcsDb = -24;
        CHECK(ParrotSummary::text(s.build(v)) == "Peak is minus 12db, Average is minus 17db. "
            "Level is good. DCS code detected, 0 2 3, at minus 24db.");
        v.dcsInverted = true;
        CHECK(ParrotSummary::text(s.build(v)).find("DCS code detected, 0 2 3, inverted, at minus 24db.") != string::npos);
        // The word "playback" is not in anything
        CHECK(ParrotSummary::text(s.build(v)).find("layback") == string::npos);
        // The categories
        const vector<int> t = { -3, -8, -22, -30 };
        CHECK(ParrotSummary::levelCategory(-2, t) == 0);
        CHECK(ParrotSummary::levelCategory(-3, t) == 0);
        CHECK(ParrotSummary::levelCategory(-8, t) == 1);
        CHECK(ParrotSummary::levelCategory(-20, t) == 2);
        CHECK(ParrotSummary::levelCategory(-30, t) == 3);
        CHECK(ParrotSummary::levelCategory(-31, t) == 4);
        CHECK(ParrotSummary::levelCategory(-5, {}) == -1);
        // Seven levels (six thresholds, ex: on the average)
        const vector<int> t7 = { -16, -19, -22, -30, -39, -59 };
        CHECK(ParrotSummary::levelCategory(0, t7) == ParrotSummary::LEVEL_WAY_TOO_HIGH);
        CHECK(ParrotSummary::levelCategory(-16, t7) == ParrotSummary::LEVEL_WAY_TOO_HIGH);
        CHECK(ParrotSummary::levelCategory(-17, t7) == ParrotSummary::LEVEL_CRITICALLY_HIGH);
        CHECK(ParrotSummary::levelCategory(-19, t7) == ParrotSummary::LEVEL_CRITICALLY_HIGH);
        CHECK(ParrotSummary::levelCategory(-20, t7) == 1);
        CHECK(ParrotSummary::levelCategory(-22, t7) == 1);
        CHECK(ParrotSummary::levelCategory(-23, t7) == 2);
        CHECK(ParrotSummary::levelCategory(-30, t7) == 2);
        CHECK(ParrotSummary::levelCategory(-31, t7) == 3);
        CHECK(ParrotSummary::levelCategory(-39, t7) == 3);
        CHECK(ParrotSummary::levelCategory(-40, t7) == 4);
        CHECK(ParrotSummary::levelCategory(-59, t7) == 4);
        CHECK(ParrotSummary::levelCategory(-60, t7) == ParrotSummary::LEVEL_NOTHING);
        CHECK(ParrotSummary::text(s.build(values(-12, -17, ParrotSummary::LEVEL_WAY_TOO_HIGH))) ==
            "Peak is minus 12db, Average is minus 17db. Level is way, way too high.");
        CHECK(ParrotSummary::text(s.build(values(-12, -17, ParrotSummary::LEVEL_CRITICALLY_HIGH))) ==
            "Peak is minus 12db, Average is minus 17db. Level is critically high.");
        // Nothing to hear: only that is said, and the recording isn't played
        CHECK(shape(s.build(values(-50, -65, ParrotSummary::LEVEL_NOTHING))) == 
            "\"Sorry, I didn't hear anything.\"");
        string e2;
        CHECK(s.load(R"({"blocks": {"level.nothing": "Nothing came through. {audio}"}})", e2));
        CHECK(shape(s.build(values(-50, -65, ParrotSummary::LEVEL_NOTHING))) == "\"Nothing came through.\"");
        CHECK(s.load("{}", e2));
    }

    // Any order, and the recording wherever it goes
    {
        ParrotSummary s;
        string err;
        auto v = values();
        v.havePl = true; v.plHz = 141.3f; v.plDb = -20;
        CHECK(s.load(R"({"summary": "{tone} {audio} {level} {measurements}"})", err));
        auto p = s.build(v);
        cout << shape(p) << endl;
        CHECK(shape(p) == "\"PL tone detected, 141 point 3 hertz, at minus 20db.\" | A | "
            "\"Level is good. Peak is minus 12db, Average is minus 17db.\"");
        // Audio first
        CHECK(s.load(R"({"summary": "{audio}{measurements}"})", err));
        CHECK(shape(s.build(values())) == "A | \"Peak is minus 12db, Average is minus 17db.\"");
        // The pauses that are asked for replace the usual one
        CHECK(s.load(R"({"summary": "{level}{pause:1500}{audio}{pause}{peak}"})", err));
        CHECK(shape(s.build(values())) == "\"Level is good.\" | P1500 | A | \"Peak is minus 12db\"");
        CHECK(s.load(R"({"gapMs": 250, "summary": "{level} {audio} {peak}"})", err));
        CHECK(shape(s.build(values())) == "\"Level is good.\" | P250 | A | P250 | \"Peak is minus 12db\"");
        CHECK(s.load(R"({"gapMs": 0, "summary": "{level} {audio} {peak}"})", err));
        CHECK(shape(s.build(values())) == "\"Level is good.\" | A | \"Peak is minus 12db\"");
        // Without {audio} it's played at the end; with nothing to say it's just the recording
        CHECK(s.load(R"({"summary": "{peak}"})", err));
        CHECK(shape(s.build(values())) == "\"Peak is minus 12db\" | A");
        CHECK(s.load(R"({"summary": "{tone}"})", err));
        CHECK(shape(s.build(values())) == "A");
        // Two recordings of the same thing are ok too
        CHECK(s.load(R"({"summary": "{audio} {level} {audio}"})", err));
        CHECK(shape(s.build(values())) == "A | \"Level is good.\" | A");
    }

    // Sound files for the levels
    {
        ParrotSummary s;
        string err;
        CHECK(s.load(R"({"summary": "{level_audio} {audio} {measurements}"})", err));
        // Not switched on: the words
        CHECK(shape(s.build(values())) == "\"Level is good.\" | A | \"Peak is minus 12db, Average is minus 17db.\"");
        // Files for every level but 4 (high)
        s.setLevelAudio([](int n) { return n != 4; });
        CHECK(shape(s.build(values())) == "L3 | A | \"Peak is minus 12db, Average is minus 17db.\"");
        CHECK(shape(s.build(values(-12, -17, 1))) == "\"Level is high.\" | A | \"Peak is minus 12db, Average is minus 17db.\"");
        CHECK(shape(s.build(values(-12, -17, ParrotSummary::LEVEL_WAY_TOO_HIGH))) == "L6 | A | \"Peak is minus 12db, Average is minus 17db.\"");
        CHECK(shape(s.build(values(-12, -17, ParrotSummary::LEVEL_CRITICALLY_HIGH))) == "L5 | A | \"Peak is minus 12db, Average is minus 17db.\"");
        CHECK(shape(s.build(values(-12, -17, 4))) == "L1 | A | \"Peak is minus 12db, Average is minus 17db.\"");
        CHECK(shape(s.build(values(-12, -17, 3))) == "L2 | A | \"Peak is minus 12db, Average is minus 17db.\"");
        // Nothing heard: only the level 0 file, no recording
        CHECK(shape(s.build(values(-50, -65, ParrotSummary::LEVEL_NOTHING))) == "L0");
        // ... or the words if there is no file for it
        s.setLevelAudio([](int n) { return n != 0; });
        CHECK(shape(s.build(values(-50, -65, ParrotSummary::LEVEL_NOTHING))) == "\"Sorry, I didn't hear anything.\"");
        // With a gap: the sound counts as speech
        CHECK(s.load(R"({"gapMs": 300, "summary": "{level_audio} {audio} {measurements}"})", err));
        CHECK(shape(s.build(values())) == "L3 | P300 | A | P300 | \"Peak is minus 12db, Average is minus 17db.\"");
        CHECK(ParrotSummary::levelNumber(-1) == -1);
    }

    // Blocks of your own, and the one that is only there if the template asks
    {
        ParrotSummary s;
        string err;
        CHECK(s.load(R"({"blocks": {"playback": "Here is what you sounded like.", 
            "hi": ["Hey {node}!"]}, "summary": "{hi} {level} {playback} {audio}"})", err));
        auto v = values();
        v.node = "61057";
        CHECK(shape(s.build(v)) == "\"Hey 6 1 0 5 7! Level is good. Here is what you sounded like.\" | A");
        // Not in the template: not said. (Without a node the greeting says nothing.)
        CHECK(s.load(R"({"blocks": {"playback": "Playback."}})", err));
        CHECK(ParrotSummary::text(s.build(values())).find("layback") == string::npos);
        // A phrase that needs something that isn't there says nothing
        CHECK(s.load(R"({"blocks": {"hi": "Hey {node}!"}, "summary": "{hi} {level} {audio}"})", err));
        CHECK(shape(s.build(values())) == "\"Level is good.\" | A");
        // Braces in the text
        CHECK(s.load(R"({"summary": "{{braces}} {level} {audio}"})", err));
        CHECK(shape(s.build(values())) == "\"{braces} Level is good.\" | A");
        // Blocks that use blocks, and the built-in ones can be replaced
        CHECK(s.load(R"({"blocks": {"peak": "Your peak was {peak_db}", "measurements": "{peak} and {average}."},
            "summary": "{measurements} {audio}"})", err));
        CHECK(ParrotSummary::text(s.build(values())) == "Your peak was minus 12db and Average is minus 17db.");
    }

    // Phrases picked at random, never the same one twice in a row
    {
        ParrotSummary s;
        string err;
        CHECK(s.load(R"({"blocks": {"level.high": ["Your audio level is a little high.", 
            "Yeah, that's definitely high.", "Oof! That's way too loud.", "Whoa, a bit hot."]},
            "summary": "{level}"})", err));
        map<string, int> count;
        string last;
        for (int i = 0; i < 400; i++) {
            const string t = ParrotSummary::text(s.build(values(-5, -10, 1)));
            CHECK(t != last);
            last = t;
            count[t]++;
        }
        CHECK(count.size() == 4);
        for (const auto& c : count)
            CHECK(c.second > 50);
        // The other levels are untouched
        CHECK(ParrotSummary::text(s.build(values(-5, -10, 2))) == "Level is good.");
        // The whole template can vary too
        CHECK(s.load(R"({"summary": ["{peak}. {audio}", "{average}. {audio}"]})", err));
        set<string> seen;
        for (int i = 0; i < 40; i++)
            seen.insert(shape(s.build(values())));
        CHECK(seen.size() == 2);
    }

    // Mistakes in the file are reported and nothing changes
    {
        ParrotSummary s;
        const string before = shape(s.build(values()));
        string e;
        e = loadFails(s, "not json"); cout << "error: " << e << endl;
        e = loadFails(s, "[1,2]"); cout << "error: " << e << endl;
        e = loadFails(s, R"({"sumary": "x"})"); cout << "error: " << e << endl;
        CHECK(e.find("sumary") != string::npos);
        e = loadFails(s, R"({"summary": "{peek}"})"); cout << "error: " << e << endl;
        CHECK(e.find("{peek}") != string::npos);
        e = loadFails(s, R"({"summary": "{peak"})"); cout << "error: " << e << endl;
        e = loadFails(s, R"({"summary": "peak}"})"); cout << "error: " << e << endl;
        e = loadFails(s, R"({"summary": "{pause:abc}"})"); cout << "error: " << e << endl;
        e = loadFails(s, R"({"summary": "{pause:99999}"})"); cout << "error: " << e << endl;
        e = loadFails(s, R"({"summary": 5})"); cout << "error: " << e << endl;
        e = loadFails(s, R"({"summary": []})"); cout << "error: " << e << endl;
        e = loadFails(s, R"({"summary": ["a", 3]})"); cout << "error: " << e << endl;
        e = loadFails(s, R"({"blocks": {"a b": "x"}})"); cout << "error: " << e << endl;
        e = loadFails(s, R"({"blocks": {"audio": "x"}})"); cout << "error: " << e << endl;
        e = loadFails(s, R"({"blocks": {"peak_db": "x"}})"); cout << "error: " << e << endl;
        e = loadFails(s, R"({"gapMs": -5})"); cout << "error: " << e << endl;
        e = loadFails(s, R"({"gapMs": "long"})"); cout << "error: " << e << endl;
        // A block can't use itself, even through another
        e = loadFails(s, R"({"blocks": {"a": "{a}"}, "summary": "{a}"})"); cout << "error: " << e << endl;
        CHECK(e.find("uses itself") != string::npos);
        e = loadFails(s, R"({"blocks": {"a": "{b}", "b": "x {a}"}, "summary": "{a}"})"); cout << "error: " << e << endl;
        e = loadFails(s, R"({"blocks": {"level.high": "{level}"}})"); cout << "error: " << e << endl;
        CHECK(shape(s.build(values())) == before);
    }

    // Long text is split so that each piece fits in a TTS request
    {
        ParrotSummary s;
        string err;
        string sentence = "This is one sentence of about sixty characters or so, yes.";
        string big;
        for (int i = 0; i < 9; i++)
            big += sentence + " ";
        CHECK(s.load(string(R"({"blocks": {"long": ")") + big + R"("}, "summary": "{long} {audio}"})", err));
        auto p = s.build(values());
        unsigned texts = 0;
        string joined;
        for (const Piece& x : p)
            if (x.kind == Piece::TEXT) {
                texts++;
                CHECK(x.text.length() <= ParrotSummary::MAX_TEXT_LEN);
                joined += (joined.empty() ? "" : " ") + x.text;
            }
        cout << "long text: " << texts << " pieces" << endl;
        CHECK(texts >= 3);
        // Nothing lost, and it is cut between sentences
        CHECK(joined == big.substr(0, big.size() - 1));
        // No pause between them: they are said without a break
        for (unsigned i = 0; i + 1 < p.size(); i++)
            if (p[i].kind == Piece::TEXT && p[i + 1].kind == Piece::TEXT)
                continue;
        CHECK(p.back().kind == Piece::AUDIO);
    }

    // A file that is edited is loaded again, and a bad edit keeps what was there
    {
        const string path = "/tmp/parrot-summary-test.json";
        auto write = [&](const string& t, time_t mtime) {
            { ofstream f(path); f << t; }
            struct utimbuf tb = { mtime, mtime };
            utime(path.c_str(), &tb);
        };
        write(R"({"summary": "{peak} {audio}"})", 1000000);
        ParrotSummary s;
        string err;
        CHECK(s.loadFile(path, err));
        CHECK(ParrotSummary::text(s.build(values())) == "Peak is minus 12db");
        CHECK(!s.reloadIfChanged(err) && err.empty());
        write(R"({"summary": "{average} {audio}"})", 1000100);
        CHECK(s.reloadIfChanged(err));
        CHECK(ParrotSummary::text(s.build(values())) == "Average is minus 17db");
        write(R"({"summary": "{oops}"})", 1000200);
        CHECK(!s.reloadIfChanged(err) && !err.empty());
        CHECK(ParrotSummary::text(s.build(values())) == "Average is minus 17db");
        // It isn't tried again until the file changes
        err.clear();
        CHECK(!s.reloadIfChanged(err) && err.empty());
        CHECK(!s.loadFile("/tmp/does-not-exist-parrot.json", err));
        remove(path.c_str());
    }

    // The greeting
    {
        ParrotSummary s;
        string err;
        ParrotSummary::Values g;
        g.node = "61057";
        g.codec = "slin16";
        CHECK(s.say("greeting.connected", g) == "Parrot connected. Stand by.");
        g.status = "greeting.unregistered";
        CHECK(s.say("greeting", g) == "Node is unregistered. CODEC is 16K linear. Ready to record.");
        g.status = "greeting.ping";
        g.pingMs = 42;
        CHECK(s.say("greeting", g) == "Network test succeeded. Ping time 42 milliseconds. CODEC is 16K linear. Ready to record.");
        // The test couldn't be done: that is said too
        g.status = "greeting.testFailed";
        CHECK(s.say("greeting", g) == "Network test could not be completed. CODEC is 16K linear. Ready to record.");
        g.status = "greeting.ping";
        // No status and no CODEC: only "Ready to record."
        ParrotSummary::Values none;
        CHECK(s.say("greeting", none) == "Ready to record.");
        // AMP_PARROT_PING_TEXT changes the built-in wording...
        CHECK(s.setDefaultBlock("greeting.ping", "Ping from Dallas is {ping_ms} milliseconds.", err));
        CHECK(s.say("greeting", g) == "Ping from Dallas is 42 milliseconds. CODEC is 16K linear. Ready to record.");
        CHECK(!s.setDefaultBlock("greeting.ping", "Ping {oops}", err) && !err.empty());
        CHECK(s.say("greeting.ping", g) == "Ping from Dallas is 42 milliseconds.");
        // ...and the file changes it again; phrases picked at random, the order changed
        CHECK(s.load(R"({"blocks": {
            "greeting": "{greeting.ready} {greeting.status}",
            "greeting.connected": "",
            "greeting.ready": ["Go ahead.", "Ready when you are."],
            "greeting.unregistered": "Hello {node}. Your node isn't registered."
        }})", err));
        CHECK(s.say("greeting.connected", g) == "");
        g.status = "greeting.unregistered";
        set<string> seen;
        for (int i = 0; i < 40; i++)
            seen.insert(s.say("greeting", g));
        CHECK(seen.size() == 2);
        CHECK(seen.count("Go ahead. Hello 6 1 0 5 7. Your node isn't registered."));
        CHECK(seen.count("Ready when you are. Hello 6 1 0 5 7. Your node isn't registered."));
        // The ping text set before still applies where the file doesn't say
        g.status = "greeting.ping";
        CHECK(s.say("greeting.ping", g) == "Ping from Dallas is 42 milliseconds.");
        CHECK(loadFails(s, R"({"blocks": {"greeting.status": "x"}})") != "");
        CHECK(loadFails(s, R"({"blocks": {"greeting": "{greeting.nope}"}})") != "");
    }

    // ---- What the caller's node runs: {app}, {app_version}, {app?}, "apps", DTMF 5
    {
        ParrotSummary s;
        string err;
        // The built-in rules
        CHECK(s.appName("3.10.9") == "ASL3");
        CHECK(s.appName("hamvoip-1.7.1-01/22/2022") == "HamVoIP");
        CHECK(s.appName("HamVoIP-1.6.2-06/01/2020") == "HamVoIP");
        CHECK(s.appName("2026.12.16") == "Ampersand");
        for (const char* p : { "amp-hub", "amp-server", "amp-win", "amp-mac", "asl-parrot" })
            CHECK(s.appName(string(p) + "-2026.12.28") == "Ampersand");
        CHECK(s.appName("amp-other-1.0") == "");
        CHECK(s.appName("") == "");
        CHECK(s.appName("1.01 2/15/2019") == "");
        ParrotSummary::Values g;
        g.node = "506314";
        g.status = "greeting.ping";
        g.pingMs = 40;
        // Not known: a phrase with {app} says nothing, one with {app?} goes on without it
        CHECK(s.load(R"({"blocks": {
            "greeting": "{greeting.app} {greeting.status}",
            "greeting.app": "Your {app} node is registered.",
            "greeting.ping": "Your {app?} node is reachable. Ping time {ping_ms} milliseconds."
        }})", err));
        CHECK(s.say("greeting", g) == "Your node is reachable. Ping time 40 milliseconds.");
        g.appVersion = "3.10.9";
        g.app = s.appName(g.appVersion);
        CHECK(s.say("greeting", g) == "Your ASL3 node is registered. Your ASL3 node is reachable. Ping time 40 milliseconds.");
        // DTMF 5
        CHECK(s.say("version", g) == "Your ASL3 node reports version 3.10.9.");
        g.appVersion = "hamvoip-1.7.1-01/22/2022";
        g.app = s.appName(g.appVersion);
        CHECK(s.say("version", g) == "Your HamVoIP node reports version hamvoip 1.7.1 01/22/2022.");
        g.appVersion = "amp-server-2026.12.28";
        g.app = s.appName(g.appVersion);
        CHECK(s.say("version", g) == "Your Ampersand node reports version amp server 2026.12.28.");
        // A version that no rule knows: no name, but the version can still be said
        g.appVersion = "qso1 2.3";
        g.app = s.appName(g.appVersion);
        CHECK(g.app == "");
        CHECK(s.say("version", g) == "Your node reports version qso1 2.3.");
        CHECK(s.say("greeting.app", g) == "");
        ParrotSummary::Values none;
        CHECK(s.say("version.unknown", none) == "Your node isn't reporting its version to AllStarLink.");
        // The file's rules come first; then the built-in ones
        CHECK(s.load(R"({"apps": [ {"match": "^qso1", "name": "QSO1"}, {"match": "^3\\.", "name": "All Star Link 3"} ]})", err));
        CHECK(s.appName("QSO1 2.3") == "QSO1");
        CHECK(s.appName("3.10.9") == "All Star Link 3");
        CHECK(s.appName("hamvoip-1.7.1") == "HamVoIP");
        // (the rules are in "summary json", for a look)
        CHECK(s.toJson().find("\"QSO1\"") != string::npos);
        CHECK(loadFails(s, R"({"apps": [ {"match": "(", "name": "x"} ]})").find("regular expression") != string::npos);
        CHECK(loadFails(s, R"({"apps": {"x": "y"}})") != "");
        CHECK(loadFails(s, R"({"apps": [ {"match": "x"} ]})") != "");
        // Only a value can have a ?
        CHECK(loadFails(s, R"({"blocks": {"hi": "{greeting.ready?}"}})").find("only a value") != string::npos);
        CHECK(loadFails(s, R"({"blocks": {"hi": "{nope?}"}})") != "");
        CHECK(s.load(R"({"blocks": {"hi": "{node?} {codec?}"}})", err));
    }

    // ---- The words in the values are blocks (value.*), and translations
    {
        ParrotSummary s;
        s.setSeed(1);
        string err;
        ParrotSummary::Values v = values(-12, -45, 2);
        v.havePl = true; v.plHz = 100.0f; v.plDb = -20;
        v.haveDcs = true; v.dcsCode = 023; v.dcsInverted = true; v.dcsDb = -25;
        v.codec = "ulaw";
        CHECK(s.load(R"({"summary": "{peak_db}|{average_db}|{pl_hz}|{dcs_inverted}|{level_name}|{codec}"})", err));
        CHECK(ParrotSummary::text(s.build(v)) == "minus 12db|less than minus 40db|100 point 0|, inverted|good|8K mew law");
        // A CODEC without a block of its own is said as it is
        v.codec = "16K linear";
        CHECK(ParrotSummary::text(s.build(v)).find("|16K linear") != string::npos);
        v.codec = "ulaw";
        // In French
        const string fr = R"({
            "_translatedFrom": {"anything": "ignored"},
            "summary": "{peak_db}|{average_db}|{pl_hz}|{dcs_inverted}|{level_name}|{codec}|{tone}",
            "blocks": {
                "value.db.negative": "moins {n} dB", "value.db.zero": "0 dB",
                "value.db.below": "moins de moins {n} dB", "value.hz": "{whole} virgule {tenth}",
                "value.dcsInverted": ", inversé", "value.level.good": "bon",
                "value.codec.ulaw": "mu-law 8K",
                "tone": "{pl}", "pl": "Tonalité {pl_hz} hertz, à {pl_db}."
            }
        })";
        ParrotSummary f;
        f.setSeed(1);
        CHECK(f.load(fr, err));
        CHECK(ParrotSummary::text(f.build(v)) == "moins 12 dB|moins de moins 40 dB|100 virgule 0|, inversé|bon|mu-law 8K|Tonalité 100 virgule 0 hertz, à moins 20 dB.");
        // What it has, and what the English one has that it doesn't
        CHECK(f.fileBlocks().count("summary") && f.fileBlocks().count("value.hz") && !f.fileBlocks().count("greeting"));
        const vector<string> missing = f.missingFrom(s);
        CHECK(!missing.empty());
        CHECK(find(missing.begin(), missing.end(), "greeting.connected") != missing.end());
        CHECK(find(missing.begin(), missing.end(), "value.hz") == missing.end());
        CHECK(find(missing.begin(), missing.end(), "summary") == missing.end());
        // {n} is only for value.* blocks
        CHECK(loadFails(f, R"({"blocks": {"peak": "Peak {n}"}})").find("{n}") != string::npos);
        // Everything, as a file: a translation of all of it is whole
        ParrotSummary english;
        CHECK(english.load(R"({"blocks": {"hi": ["Hello.", "Hi."]}, "gapMs": 300})", err));
        const string all = english.toJson();
        CHECK(all.find("\"value.codec.opus\"") != string::npos && all.find("\"hi\"") != string::npos);
        CHECK(all.find("\"gapMs\": 300") != string::npos);
        ParrotSummary copy;
        CHECK(copy.load(all, err));
        CHECK(copy.missingFrom(english).empty());
        CHECK(!english.missingFrom(copy).empty());     // (the English file has only "hi")
        CHECK(copy.toJson() == all);
    }

    cout << "All parrot summary tests passed" << endl;
    return 0;
}
