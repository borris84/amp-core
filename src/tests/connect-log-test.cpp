/*
 The connection log's lines (Supermon's format), the file they go to, and the lines of 
 Direwolf's log, and what is said for a packet.
*/
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>

#include "kc1fsz-tools/linux/MTLog.h"

#include "AprsDecoder.h"
#include "ConnectLog.h"
#include "LogFile.h"
#include "NodeDatabase.h"

using namespace std;
using namespace kc1fsz;
using namespace kc1fsz::amp;

static int failures = 0;
#define CHECK(c) do { if (!(c)) { failures++; cout << "FAIL line " << __LINE__ << ": " << #c << endl; } } while (0)
#define SAME(a, b) do { const string x = (a), y = (b); if (x != y) { failures++; \
    cout << "FAIL line " << __LINE__ << ":\n  got  " << x << "\n  want " << y << endl; } } while (0)

static string slurp(const string& p) {
    ifstream f(p);
    stringstream s;
    s << f.rdbuf();
    return s.str();
}

int main(int, const char**) {
    setenv("TZ", "EST5EDT", 1);
    tzset();
    MTLog log;
    const string dir = "/tmp/connect-log-test";
    filesystem::remove_all(dir);
    filesystem::create_directories(dir);

    NodeDatabase db(log);
    { ofstream(dir + "/astdb.txt") << "2000|W1AW|ARRL  HQ|Newington, CT\n"; }
    CHECK(db.loadFile(dir + "/astdb.txt"));
    const time_t now = 1798553702;   // 2026-12-29 14:15:02 UTC
    auto line = [&](const ConnectEvent& e) { 
        return ConnectLog::line(e, "503681", &db, [](const string& c) { return c == "N2DYI-L" ? 1234u : 0u; }, now); };
    const string T = "Tue Dec 29 09:15:02 EST 2026 == 503681 ";
    SAME(line({ .node = "2000", .ip = "192.0.2.1" }), T + "Connected AllStar 2000 <=IN== W1AW ARRL HQ Newington, CT (192.0.2.1)");
    SAME(line({ .node = "2000", .ip = "192.0.2.1", .outbound = true }), 
        T + "Connected AllStar 2000 =OUT=> W1AW ARRL HQ Newington, CT (192.0.2.1)");
    SAME(line({ .up = false, .node = "2000", .ip = "192.0.2.1", .outbound = true }), 
        T + "Disconnected AllStar 2000 =v= W1AW ARRL HQ Newington, CT (192.0.2.1)");
    // (not in the list: the form that other log viewers read)
    SAME(line({ .node = "503680", .ip = "192.0.2.2" }), T + "Connected AllStar 503680 <=IN== (192.0.2.2)");
    SAME(line({ .node = "1999" }), T + "Connected AllStar 1999 <=IN==");
    SAME(line({ .node = "W1AW", .ip = "192.0.2.3", .app = true }), 
        T + "Connected Callsign W1AW <=IN== IaxRpt or Web Transceiver client (192.0.2.3)");
    SAME(line({ .node = "W1AW-P", .app = true }), T + "Connected Callsign W1AW-P <=IN== Phone Portal client");
    SAME(line({ .node = "N2DYI-L", .ip = "192.0.2.4", .echoLink = true }), 
        T + "Connected EchoLink 3001234 <=IN== N2DYI-L [EchoLink 1234] (192.0.2.4)");
    SAME(line({ .node = "K1XYZ", .echoLink = true }), T + "Connected EchoLink K1XYZ <=IN== K1XYZ");
    SAME(line({ .node = "bad\nname|x", .app = true }), 
        T + "Connected Callsign bad name x <=IN== IaxRpt or Web Transceiver client");

    // The file: a folder that isn't there yet, the header once, moved away, and one that can't be written
    const string path = dir + "/new/x.log";
    {
        LogFile f(log, path, "header");
        SAME(slurp(path), "header\n");
        for (int i = 0; i < 100; i++)
            f.write("a" + to_string(i));
        this_thread::sleep_for(chrono::milliseconds(200));
        CHECK(slurp(path).ends_with("a98\na99\n"));
        filesystem::rename(path, path + ".1");
        f.write("b");
    }
    SAME(slurp(path), "header\nb\n");
    { LogFile f(log, path, "header"); f.write("c"); }
    SAME(slurp(path), "header\nb\nc\n");
    { LogFile f(log, "/proc/nothing/x.log"); f.write("c"); }

    SAME(AprsDecoder::logLine("0,1798549765,2026-12-29T13:09:25Z,W1AW-9,W1AW-9,51(14/14),0,\",\",x", "503680"), 
        "503680,1798549765,2026-12-29T13:09:25Z,W1AW-9,W1AW-9,51(14/14),0,\",\",x");
    CHECK(AprsDecoder::logLine(AprsDecoder::HEADER, "1").empty() && AprsDecoder::logLine("", "1").empty() && 
        AprsDecoder::logLine("Dire Wolf, x", "1").empty());

    // A comment with a line end in it, half a line, and a quote that isn't closed
    {
        string t = "h,x\n0,1,\"a, b\r\n\"\n0,2,c \n\n0,3,\"d,\n0,4,e\n0,5", l;
        vector<string> got;
        while (AprsDecoder::nextLine(t, l))
            got.push_back(l);
        CHECK((got == vector<string>{ "h,x", "0,1,\"a, b\"", "0,2,c", "", "0,3,\"d,\"", "0,4,e" }) && t == "0,5");
        t = "0,1,\"a, b\n";
        CHECK(!AprsDecoder::nextLine(t, l));
        t += "\"\n";
        CHECK(AprsDecoder::nextLine(t, l) && l == "0,1,\"a, b\"" && t.empty());
    }

    const string say = "Attention! APRS beacon detected from $call.";
    SAME(AprsDecoder::announcement(say, "W1AW-9", "2000"), "Attention! APRS beacon detected from W 1 A W dash 9.");
    SAME(AprsDecoder::announcement("$node: $call, $calling $", "n1aaa$node", "2000"), "2 0 0 0: N 1 A A A N O D E, N 1 A A A N O D Eing $");

    cout << (failures ? "Connection log tests FAILED" : "Connection log tests passed") << endl;
    return failures ? 1 : 0;
}
