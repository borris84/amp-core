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
#pragma once

#include <cstring>
#include <string>

namespace kc1fsz {
    namespace amp {

/**
 * Where UTF-8 text can be cut so that it holds at most maxBytes, without cutting 
 * a character in two (a character is 1 to 4 bytes: Thai's are 3). Text cut in 
 * the middle of a character isn't UTF-8, and JSON (ex: a request to ElevenLabs)
 * refuses it.
 * @returns The number of bytes to keep (all of them if they fit).
 */
inline size_t utf8CutLength(const char* s, size_t len, size_t maxBytes) {
    if (len <= maxBytes)
        return len;
    size_t n = maxBytes;
    // Back up to the first byte of the character that would be cut (the bytes
    // after the first one are 10xxxxxx)
    while (n > 0 && ((unsigned char)s[n] & 0xC0) == 0x80)
        n--;
    return n;
}

inline size_t utf8CutLength(const std::string& s, size_t maxBytes) {
    return utf8CutLength(s.data(), s.size(), maxBytes);
}

/**
 * strcpyLimited() for UTF-8: copies as much of source as fits in target (size
 * bytes, with the terminating 0), and never part of a character.
 */
inline void strcpyUtf8Limited(char* target, const char* source, size_t size) {
    if (size == 0)
        return;
    const size_t n = utf8CutLength(source, std::strlen(source), size - 1);
    std::memcpy(target, source, n);
    target[n] = 0;
}

    }
}
