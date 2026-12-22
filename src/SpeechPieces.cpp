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
#include <cctype>

#include "SpeechPieces.h"

using namespace std;

namespace kc1fsz {
    namespace amp {

static string trimmed(const string& s) {
    size_t a = 0, b = s.size();
    while (a < b && isspace((unsigned char)s[a])) a++;
    while (b > a && isspace((unsigned char)s[b - 1])) b--;
    return s.substr(a, b - a);
}

// One or two letters, the first a capital, just before position i (a "."):
// "St", "Mr", "U.S" (an abbreviation, not the end of a sentence)
static bool abbreviationBefore(const string& s, size_t i) {
    size_t j = i;
    while (j > 0 && isalpha((unsigned char)s[j - 1]))
        j--;
    const size_t n = i - j;
    return n >= 1 && n <= 2 && isupper((unsigned char)s[j]);
}

void splitSpeech(const string& text, bool clauses, vector<SpeechPiece>& out) {
    out.clear();
    string cur;
    auto cut = [&](SpeechPiece::End end) {
        const string t = trimmed(cur);
        cur.clear();
        if (!t.empty())
            out.push_back({ t, end });
    };
    const size_t n = text.size();
    for (size_t i = 0; i < n; ) {
        const unsigned char c = text[i];
        const bool spaceAfter1 = i + 1 >= n || isspace((unsigned char)text[i + 1]);
        // ASCII: followed by a space (or the end)
        if ((c == '.' || c == '!' || c == '?') && spaceAfter1 && i + 1 < n &&
            !(c == '.' && abbreviationBefore(text, i))) {
            cur += (char)c;
            i++;
            cut(SpeechPiece::SENTENCE);
            continue;
        }
        if (clauses && c == ',' && spaceAfter1 && i + 1 < n) {
            cur += (char)c;
            i++;
            cut(SpeechPiece::CLAUSE);
            continue;
        }
        // UTF-8 marks: 3-byte CJK and Devanagari (no space needed after the
        // CJK ones), 2-byte Arabic (with a space after)
        if (i + 3 <= n && c >= 0xE0) {
            const string m = text.substr(i, 3);
            const bool more = i + 3 < n;
            SpeechPiece::End e = SpeechPiece::LAST;
            if (m == "\xE3\x80\x82" || m == "\xEF\xBC\x81" || m == "\xEF\xBC\x9F")   // 。！？
                e = SpeechPiece::SENTENCE;
            else if (m == "\xE0\xA5\xA4" && (i + 3 >= n || isspace((unsigned char)text[i + 3])))  // ।
                e = SpeechPiece::SENTENCE;
            else if (clauses && (m == "\xEF\xBC\x8C" || m == "\xE3\x80\x81"))  // ，、
                e = SpeechPiece::CLAUSE;
            if (e != SpeechPiece::LAST && more) {
                cur += m;
                i += 3;
                cut(e);
                continue;
            }
        }
        if (i + 2 < n && c == 0xD8 && isspace((unsigned char)text[i + 2])) {
            const unsigned char d = text[i + 1];
            SpeechPiece::End e = SpeechPiece::LAST;
            if (d == 0x9F)                  // ؟
                e = SpeechPiece::SENTENCE;
            else if (clauses && d == 0x8C)  // ،
                e = SpeechPiece::CLAUSE;
            if (e != SpeechPiece::LAST) {
                cur += text.substr(i, 2);
                i += 2;
                cut(e);
                continue;
            }
        }
        cur += (char)c;
        i++;
    }
    cut(SpeechPiece::LAST);
    if (!out.empty())
        out.back().end = SpeechPiece::LAST;
}

    }
}
