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

#include <cstdint>
#include <string>
#include <vector>

namespace kc1fsz {
    namespace amp {

/**
 * Speech kept on disk, so that it is paid for only once, also across restarts:
 * one file a piece of speech (48 kHz 16-bit mono), named after a hash of its
 * key (the voice, model, speed, language and text), with the key inside so a
 * hash that matches another key is never taken for it. When the files come to
 * more than the most allowed, the ones that were used longest ago are deleted.
 * Not thread-safe (the TTS thread uses it).
 */
class SpeechCache {
public:

    /**
     * @param dir Where the files go (made if it isn't there).
     * @param maxBytes The most the files may come to.
     * @returns false (and why) if the folder can't be used: the cache is off.
     */
    bool open(const std::string& dir, uint64_t maxBytes, std::string& err);

    bool isOpen() const { return !_dir.empty(); }

    /** @returns true if the speech is there (and it is marked as just used). */
    bool get(const std::string& key, std::vector<int16_t>& pcm);

    /** @returns false (and why) if it couldn't be kept. */
    bool put(const std::string& key, const std::vector<int16_t>& pcm, std::string& err);

    unsigned count() const { return _count; }
    uint64_t bytes() const { return _bytes; }
    const std::string& dir() const { return _dir; }

    /** The file name for a key (public for tests). */
    static std::string fileName(const std::string& key);

private:

    // Deletes the files used longest ago, down to 90% of the most allowed
    void _makeRoom();

    std::string _dir;
    uint64_t _maxBytes = 0;
    uint64_t _bytes = 0;
    unsigned _count = 0;
};

    }
}
