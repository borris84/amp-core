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
 * Cutting UTF-8 text to fit (Utf8.h), and JSON with text that isn't UTF-8.
 */
#include <cassert>
#include <iostream>
#include <string>

#include <nlohmann/json.hpp>

#include "Utf8.h"

using namespace std;
using namespace kc1fsz::amp;

int main(int, const char**) {
    // "ก" is E0 B8 81
    const string ko = "\xE0\xB8\x81";
    const string s = "ab" + ko + ko;   // 8 bytes
    assert(utf8CutLength(s, 100) == 8);
    assert(utf8CutLength(s, 8) == 8);
    // Inside the second character: back to its start
    assert(utf8CutLength(s, 7) == 5);
    assert(utf8CutLength(s, 6) == 5);
    assert(utf8CutLength(s, 5) == 5);
    // Inside the first one
    assert(utf8CutLength(s, 4) == 2);
    assert(utf8CutLength(s, 3) == 2);
    assert(utf8CutLength(s, 2) == 2);
    assert(utf8CutLength(s, 0) == 0);
    // 4-byte characters (an emoji: F0 9F 98 80)
    const string e = "x\xF0\x9F\x98\x80y";
    assert(utf8CutLength(e, 4) == 1);
    assert(utf8CutLength(e, 5) == 5);

    // strcpyUtf8Limited: what fits, whole characters
    char buf[8];
    strcpyUtf8Limited(buf, s.c_str(), sizeof(buf));     // 7 bytes fit
    assert(string(buf) == "ab" + ko);
    strcpyUtf8Limited(buf, "abc", sizeof(buf));
    assert(string(buf) == "abc");
    char one[1];
    strcpyUtf8Limited(one, s.c_str(), sizeof(one));
    assert(one[0] == 0);

    // A long Thai text (as in the parrot's crash): any cut is valid JSON text
    string thai;
    for (int i = 0; i < 400; i++)
        thai += ko;
    for (size_t max = 250; max < 260; max++) {
        nlohmann::json j;
        j["text"] = thai.substr(0, utf8CutLength(thai, max));
        j.dump();   // (throws if it isn't UTF-8)
    }

    // Text that isn't UTF-8: dump() throws, with the replace handler it doesn't
    nlohmann::json bad;
    bad["text"] = thai.substr(0, 254);   // (inside the 85th character)
    bool threw = false;
    try { bad.dump(); } catch (const nlohmann::json::type_error&) { threw = true; }
    assert(threw);
    const string out = bad.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
    assert(out.find("\xEF\xBF\xBD") != string::npos);   // U+FFFD

    cout << "UTF-8 tests passed" << endl;
    return 0;
}
