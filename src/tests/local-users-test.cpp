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
// The local IAX users file (LocalUsersFile) and LineIAX2::callsignOf()
#undef NDEBUG
#include <cassert>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

#include "kc1fsz-tools/linux/MTLog.h"
#include "LocalUsersFile.h"
#include "LineIAX2.h"

using namespace std;
using namespace kc1fsz;

static void callsigns() {
    assert(LineIAX2::callsignOf("N2DYI") == "N2DYI");
    assert(LineIAX2::callsignOf("n2dyi Dustin") == "N2DYI");
    assert(LineIAX2::callsignOf("\"K6DLK\" <1234>") == "K6DLK");
    assert(LineIAX2::callsignOf("N2DYI-P") == "N2DYI");
    assert(LineIAX2::callsignOf("VE3/N2DYI") == "VE3/N2DYI");
    assert(LineIAX2::callsignOf("Dustin") == "");      // no digit
    assert(LineIAX2::callsignOf("12345") == "");       // no letter
    assert(LineIAX2::callsignOf("A1") == "");          // too short
    assert(LineIAX2::callsignOf("") == "");
    assert(LineIAX2::callsignOf(nullptr) == "");
    cout << "callsigns ok" << endl;
}

static void parsing() {
    const vector<string> reserved = { "radio", "allstar-public", "amptrunk" };
    map<string, LocalIAXUser> users;
    vector<string> errors;
    amp::LocalUsersFile::parse(
        "; a comment\n"
        "# another\n"
        "[n2dyi]\n"
        "secret = abc=def;ghi#jkl  \n"       // anything after the = is the secret
        "callsign = n2dyi\n"
        "nodes = 503685, 506314   ; two of them\n"
        "\n"
        "[iaxuser]\n"
        "Secret=shared-secret-1234\n"
        "callsigns = n2dyi, K6DLK w1aw\n"
        "calltoken = no  # an old client\n"
        "\n"
        "[radio]\n"
        "secret = x\n"
        "[nosecret]\n"
        "callsign = callerid\n"
        "[bad name!]\n"
        "[n2dyi]\n"
        "secret = second\n"
        "[other]\n"
        "secret = s\n"
        "colour = blue\n"
        "calltoken = maybe\n"
        "just words\n",
        reserved, users, errors);
    for (const string& e : errors)
        cout << "  " << e << endl;
    assert(users.size() == 3);
    const LocalIAXUser& a = users.at("n2dyi");
    assert(a.secret == "abc=def;ghi#jkl");
    assert(a.callsign == "N2DYI");
    assert(a.nodes == vector<string>({ "503685", "506314" }));
    assert(a.callsigns.empty() && a.callToken);
    const LocalIAXUser& b = users.at("iaxuser");
    assert(b.secret == "shared-secret-1234" && b.callsign.empty() && !b.callToken);
    assert(b.callsigns == vector<string>({ "N2DYI", "K6DLK", "W1AW" }));
    assert(users.count("other") && !users.count("radio") && !users.count("nosecret"));
    auto has = [&errors](const string& t) {
        for (const string& e : errors) if (e.find(t) != string::npos) return true;
        return false;
    };
    assert(has("line 13: radio can't be a user"));
    assert(has("nosecret has no secret"));
    assert(has("isn't a user name"));
    assert(has("n2dyi is there twice"));
    assert(has("\"colour\" isn't a setting"));
    assert(has("calltoken is yes or no"));
    assert(has("\"just words\" isn't a setting"));
    cout << "parsing ok" << endl;
}

static void file() {
    MTLog log;
    const string path = "/tmp/local-users-test.conf";
    remove(path.c_str());
    amp::LocalUsersFile f(log, path, { "radio" });
    LocalIAXUser u;
    assert(!f.any() && !f.find("n2dyi", u));
    { ofstream o(path); o << "[n2dyi]\nsecret = one-two-three-four\n"; }
    this_thread::sleep_for(chrono::milliseconds(2100));
    assert(f.find("n2dyi", u) && u.secret == "one-two-three-four");
    // Changed: read again (after 2 s)
    { ofstream o(path); o << "[k6dlk]\nsecret = five-six-seven-eight\n"; }
    this_thread::sleep_for(chrono::milliseconds(2100));
    assert(!f.find("n2dyi", u) && f.find("k6dlk", u));
    remove(path.c_str());
    this_thread::sleep_for(chrono::milliseconds(2100));
    assert(!f.any());
    cout << "file ok" << endl;
}

int main(int, const char**) {
    callsigns();
    parsing();
    file();
    return 0;
}
