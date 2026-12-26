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
 * Tests for the counters behind the ASL stats report, and the report format.
 */
#include <cassert>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

#include "StatsCounters.h"
#include "StatsTask.h"

using namespace std;
using namespace kc1fsz;
using namespace kc1fsz::amp;

#define CHECK(cond) do { if (!(cond)) { \
    cout << "FAILED line " << __LINE__ << ": " #cond << endl; exit(1); } } while (0)

int main(int, const char**) {

    // Nothing has happened
    {
        StatsCounters c;
        auto s = c.snapshot(1000);
        CHECK(s.totalKeyups == 0 && s.totalTxMs == 0 && s.totalKerchunks == 0);
        CHECK(!s.keyed && s.keyTimeSec == 0 && s.timeouts == 0 && s.totalExecdCommands == 0);
        CHECK(c.getNodeList().empty());
    }

    // Two calls transmit at the same time for 10 seconds each: 20 seconds and
    // two keyups, not 10
    {
        StatsCounters c;
        c.keyup(1000);
        c.keyup(1000);
        auto s = c.snapshot(1003);
        CHECK(s.keyed && s.totalKeyups == 2 && s.keyTimeSec == 3);
        c.addTxMs(10000);
        c.addTxMs(10000);
        c.unkey(1010, 10000);
        // One is still keyed
        s = c.snapshot(1011);
        CHECK(s.keyed && s.keyTimeSec == 1);
        c.unkey(1010, 10000);
        s = c.snapshot(1012);
        CHECK(!s.keyed && s.totalTxMs == 20000 && s.totalKeyups == 2);
        CHECK(s.totalKerchunks == 0);
        // The time since the last key/unkey keeps going
        s = c.snapshot(1070);
        CHECK(s.keyTimeSec == 60);
    }

    // Kerchunks are short transmissions
    {
        StatsCounters c;
        c.keyup(5);
        c.unkey(5, StatsCounters::KERCHUNK_MAX_MS - 1);
        c.keyup(6);
        c.unkey(8, StatsCounters::KERCHUNK_MAX_MS);
        auto s = c.snapshot(10);
        CHECK(s.totalKerchunks == 1 && s.totalKeyups == 2);
    }

    // Every key/unkey changes the event sequence
    {
        StatsCounters c;
        const uint32_t a = c.snapshot(1).keyEventSeq;
        c.keyup(1);
        const uint32_t b = c.snapshot(1).keyEventSeq;
        c.unkey(2, 1000);
        const uint32_t d = c.snapshot(2).keyEventSeq;
        CHECK(a != b && b != d);
        c.addTimeout();
        c.addExecdCommand();
        c.addExecdCommand();
        auto s = c.snapshot(3);
        CHECK(s.timeouts == 1 && s.totalExecdCommands == 2 && s.keyEventSeq == d);
    }

    // The node list can be set and cleared
    {
        StatsCounters c;
        c.setNodeList("T1234,T5678");
        CHECK(c.getNodeList() == "T1234,T5678");
        c.setNodeList("");
        CHECK(c.getNodeList().empty());
    }

    // The report is what app_rpt sends: same names, same order, TX time in whole
    // seconds (125.999 is 125, as in app_rpt)
    {
        StatsCounters c;
        c.keyup(100);
        c.addTxMs(125999);
        c.unkey(226, 125999);
        c.keyup(300);
        c.unkey(300, 100);
        c.addTimeout();
        c.addExecdCommand();
        c.keyup(310);
        const string r = StatsTask::formatReport("http://stats.example/uhandler.php", "61057", 
            311, 7, "T1234,T5678", "20260609.0", 3600, c.snapshot(311));
        cout << r << endl;
        CHECK(r == "http://stats.example/uhandler.php?node=61057&time=311&seqno=7"
            "&nodes=T1234,T5678&apprptvers=20260609.0&apprptuptime=3600"
            "&totalkerchunks=1&totalkeyups=3&totaltxtime=125&timeouts=1"
            "&totalexecdcommands=1&keyed=1&keytime=1");
        const string k = StatsTask::formatKeyReport("http://stats.example/uhandler.php", "61057",
            312, 8, c.snapshot(312));
        cout << k << endl;
        CHECK(k == "http://stats.example/uhandler.php?node=61057&time=312&seqno=8&keyed=1&keytime=2");
    }

    // Key reports: however busy the node is, never more than the 60 in 5 minutes
    // that the server takes (and the clock may wrap meanwhile)
    {
        KeyReportPacer p;
        const uint32_t start = 0xffffffffu - 400000;
        vector<uint32_t> sent;
        for (uint32_t t = 0; t < 3600 * 1000; t += 1000)
            if (p.take(start + t))
                sent.push_back(t);
        // The first ones go out right away, then it's one every 10 s
        CHECK(sent.size() > KeyReportPacer::BURST && sent[KeyReportPacer::BURST - 1] <= 30000);
        CHECK(sent.size() >= 380 && sent.size() <= 390);
        for (size_t i = 0; i < sent.size(); i++) {
            size_t n = 0;
            for (size_t j = i; j < sent.size() && sent[j] < sent[i] + 300 * 1000; j++)
                n++;
            CHECK(n <= 60);
        }
        // Quiet for a while: a burst again
        const uint32_t later = start + 3600 * 1000 + 300 * 1000;
        for (unsigned i = 0; i < KeyReportPacer::BURST; i++)
            CHECK(p.take(later));
        CHECK(!p.take(later));
    }

    // After a 429: nothing for a minute, or as long as the server says (within
    // reason), then one at a time
    {
        KeyReportPacer p;
        CHECK(p.take(1000));
        p.refused(1000, 0);
        CHECK(!p.take(2000) && !p.take(60999));
        CHECK(p.take(61000));
        p.refused(61000, 200);
        CHECK(!p.take(260999) && p.take(261000));
        p.refused(261000, 1000000000L);
        CHECK(!p.take(261000 + KeyReportPacer::MAX_HOLD_MS - 1));
        CHECK(p.take(261000 + KeyReportPacer::MAX_HOLD_MS));
        p.refused(0, -5);
        CHECK(!p.take(59999) && p.take(60000));
    }

    cout << "All stats tests passed" << endl;
    return 0;
}
