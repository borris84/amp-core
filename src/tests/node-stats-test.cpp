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
 * Tests for reading what a node reports to the AllStarLink stats (its version).
 */
#include <iostream>
#include <string>

#include "NodeStats.h"

using namespace std;
using namespace kc1fsz;

#define CHECK(cond) do { if (!(cond)) { \
    cout << "FAILED line " << __LINE__ << ": " #cond << endl; exit(1); } } while (0)

// The API's answer, cut down to what is read (the time is a string in it)
static string answer(const string& time, const string& vers) {
    return R"({"stats": {"id": 8376, "node": 506314, "data": {"apprptuptime": "126", "apprptvers": )" +
        vers + R"(, "time": )" + time + R"(, "nodes": "T506317", "links": ["506317"]}}, "node": {"name": 506314}})";
}

int main(int, const char**) {
    const time_t now = 1797039919;

    NodeStats::Info i = NodeStats::parse(answer("\"1797039900\"", "\"3.10.9\""), now);
    CHECK(i.reporting && i.version == "3.10.9" && i.ageSec == 19);

    i = NodeStats::parse(answer("1797039800", "\"hamvoip-1.7.1-01/22/2022\""), now);
    CHECK(i.reporting && i.version == "hamvoip-1.7.1-01/22/2022");

    // Too old: not reporting
    i = NodeStats::parse(answer("\"1797000000\"", "\"3.10.9\""), now);
    CHECK(!i.reporting && i.version.empty() && !i.why.empty());
    CHECK(NodeStats::parse(answer("\"1797039000\"", "\"3.10.9\""), now, 600).reporting == false);
    CHECK(NodeStats::parse(answer("\"1797039000\"", "\"3.10.9\""), now, 1200).reporting == true);

    // No version (some nodes send none)
    CHECK(!NodeStats::parse(answer("\"1797039900\"", "\"\""), now).reporting);
    CHECK(!NodeStats::parse(answer("\"1797039900\"", "null"), now).reporting);

    // Not an answer: a node with no stats, a web page (too many questions)
    CHECK(!NodeStats::parse("[]", now).reporting);
    CHECK(!NodeStats::parse("<!DOCTYPE html><html></html>", now).reporting);
    CHECK(!NodeStats::parse(R"({"stats": null})", now).reporting);
    CHECK(!NodeStats::parse(R"({"stats": {"data": {"apprptvers": "3.10.9"}}})", now).reporting);
    CHECK(!NodeStats::parse(answer("\"soon\"", "\"3.10.9\""), now).reporting);

    // Only what can be said
    i = NodeStats::parse(answer("\"1797039900\"", "\"3.10\\n.9\""), now);
    CHECK(i.reporting && i.version == "3.10.9");
    i = NodeStats::parse(answer("\"1797039900\"", "\"" + string(100, 'x') + "\""), now);
    CHECK(i.reporting && i.version.size() == 60);

    cout << "All node stats tests passed" << endl;
    return 0;
}
