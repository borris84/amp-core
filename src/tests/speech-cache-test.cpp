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
 * Speech kept on disk (SpeechCache) and cut into sentences and clauses (SpeechPieces).
 */
#include <cassert>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

#include "SpeechCache.h"
#include "SpeechPieces.h"

using namespace std;
using namespace kc1fsz::amp;
namespace fs = std::filesystem;

static vector<string> texts(const string& s, bool clauses) {
    vector<SpeechPiece> p;
    splitSpeech(s, clauses, p);
    vector<string> out;
    for (auto& x : p)
        out.push_back(x.text);
    return out;
}

static void testPieces() {
    using V = vector<string>;
    vector<SpeechPiece> p;
    splitSpeech("Peak is minus 8db, Average is minus 23db.", true, p);
    assert(p.size() == 2 && p[0].text == "Peak is minus 8db," && p[0].end == SpeechPiece::CLAUSE &&
        p[1].text == "Average is minus 23db." && p[1].end == SpeechPiece::LAST);
    assert(texts("Peak is minus 8db, Average is minus 23db.", false) == V{"Peak is minus 8db, Average is minus 23db."});
    splitSpeech("App user authenticated. CODEC is Opus. [happy] Let's do this!", true, p);
    assert(p.size() == 3 && p[0].text == "App user authenticated." && p[0].end == SpeechPiece::SENTENCE &&
        p[1].text == "CODEC is Opus." && p[2].text == "[happy] Let's do this!" && p[2].end == SpeechPiece::LAST);
    // Numbers, abbreviations
    assert(texts("PL tone detected, 100 point 0 hertz, at minus 30db.", true) == 
        V({"PL tone detected,", "100 point 0 hertz,", "at minus 30db."}));
    assert(texts("A tone of 14.5 hertz. Done.", true) == V({"A tone of 14.5 hertz.", "Done."}));
    assert(texts("Ping from St. Louis, Missouri is 34 milliseconds.", false) == 
        V{"Ping from St. Louis, Missouri is 34 milliseconds."});
    assert(texts("Made in the U.S. Go ahead.", false) == V{"Made in the U.S. Go ahead."});
    assert(texts("Are you there? Yes! Go ahead.", false) == V({"Are you there?", "Yes!", "Go ahead."}));
    // One piece, extra spaces, nothing
    assert(texts("  Welcome to the test  ", true) == V{"Welcome to the test"});
    assert(texts("", true).empty());
    assert(texts("Ends with a comma,", true) == V{"Ends with a comma,"});
    // CJK: 。 and 、 with no space after them; Arabic ، and ؟ with one
    assert(texts("\xE6\x8E\xA5\xE7\xB6\x9A\xE3\x80\x82\xE5\xBE\x85\xE6\xA9\x9F\xE3\x80\x81\xE3\x81\xA9\xE3\x81\x86\xE3\x81\x9E\xE3\x80\x82", true) ==
        V({"\xE6\x8E\xA5\xE7\xB6\x9A\xE3\x80\x82", "\xE5\xBE\x85\xE6\xA9\x9F\xE3\x80\x81", "\xE3\x81\xA9\xE3\x81\x86\xE3\x81\x9E\xE3\x80\x82"}));
    assert(texts("\xD9\x85\xD8\xB1\xD8\xAD\xD8\xA8\xD8\xA7\xD8\x8C \xD8\xAA\xD9\x81\xD8\xB6\xD9\x84\xD8\x9F \xD9\x86\xD8\xB9\xD9\x85", true) ==
        V({"\xD9\x85\xD8\xB1\xD8\xAD\xD8\xA8\xD8\xA7\xD8\x8C", "\xD8\xAA\xD9\x81\xD8\xB6\xD9\x84\xD8\x9F", "\xD9\x86\xD8\xB9\xD9\x85"}));
    // Thai: no marks, one piece
    const string th = "\xE0\xB8\xAA\xE0\xB8\xA7\xE0\xB8\xB1\xE0\xB8\xAA\xE0\xB8\x94\xE0\xB8\xB5 \xE0\xB8\x84\xE0\xB8\xA3\xE0\xB8\xB1\xE0\xB8\x9A";
    assert(texts(th, true) == V{th});
    cout << "pieces ok" << endl;
}

static void testCache() {
    const fs::path dir = fs::temp_directory_path() / "speech-cache-test";
    fs::remove_all(dir);
    string err;
    SpeechCache c;
    assert(c.open(dir.string(), 1024 * 1024, err) && c.count() == 0 && c.bytes() == 0);
    vector<int16_t> pcm{ 1, -2, 300, -32768, 32767 }, got;
    assert(!c.get("k1", got));
    assert(c.put("k1", pcm, err));
    assert(c.get("k1", got) && got == pcm);
    assert(c.count() == 1 && c.bytes() > 10);
    // Another key isn't it
    assert(!c.get("k2", got));
    // The same file name with another key inside: not taken for it
    {
        const fs::path f = dir / SpeechCache::fileName("k2");
        fs::copy_file(dir / SpeechCache::fileName("k1"), f);
        assert(!c.get("k2", got));
        fs::remove(f);
    }
    // A file left half written is cleared away at the start; the rest is counted
    { ofstream t(dir / "0123456789abcdef.pcm.tmp"); t << "x"; }
    SpeechCache c2;
    assert(c2.open(dir.string(), 1024 * 1024, err) && c2.count() == 1 && c2.bytes() == c.bytes());
    assert(!fs::exists(dir / "0123456789abcdef.pcm.tmp"));
    assert(c2.get("k1", got) && got == pcm);

    // Over the most: the ones used longest ago go first
    fs::remove_all(dir);
    SpeechCache s;
    vector<int16_t> big(1000, 7);      // ~2 KB a piece
    assert(s.open(dir.string(), 7000, err));
    assert(s.put("a", big, err));
    this_thread::sleep_for(chrono::milliseconds(20));
    assert(s.put("b", big, err));
    this_thread::sleep_for(chrono::milliseconds(20));
    assert(s.put("c", big, err));
    this_thread::sleep_for(chrono::milliseconds(20));
    assert(s.get("a", got));           // a is used again: b is now the oldest, then c
    this_thread::sleep_for(chrono::milliseconds(20));
    assert(s.put("d", big, err));
    this_thread::sleep_for(chrono::milliseconds(20));
    assert(s.put("e", big, err));      // each over 7000: down to 6300
    assert(s.bytes() <= 6300 && s.count() == 3);
    assert(s.get("a", got) && s.get("d", got) && s.get("e", got));
    assert(!s.get("b", got) && !s.get("c", got));
    // The same key again: replaced, not counted twice
    assert(s.put("e", big, err) && s.count() == 3);

    // A folder that can't be made
    SpeechCache bad;
    { ofstream f(dir / "afile"); f << "x"; }
    assert(!bad.open((dir / "afile" / "sub").string(), 1000, err) && !bad.isOpen() && !err.empty());
    assert(!bad.get("a", got) && !bad.put("a", big, err));
    fs::remove_all(dir);
    cout << "cache ok" << endl;
}

int main(int, const char**) {
    testPieces();
    testCache();
    return 0;
}
