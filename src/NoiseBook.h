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
#include <ctime>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace kc1fsz {
    namespace amp {

/**
 * What the noise check knows about nodes and app users by name, so that it is still known
 * when they have been dropped and call again: how many of their transmissions were muted
 * for noise, and until when they may not connect. Only in memory. Thread-safe.
 *
 * Names are compared without regard to case. nowMs is always the same monotonic clock.
 */
class NoiseBook {
public:

    struct Entry {
        std::string name;
        unsigned strikes = 0;
        // The last time it was muted
        uint64_t lastMs = 0;
        // The most nodes that were behind it
        unsigned behind = 0;
        // 0: not blocked
        uint64_t blockedUntilMs = 0;
    };

    /** How long it is remembered after the last noise */
    void setForgetMs(uint64_t ms) { std::lock_guard<std::mutex> g(_mutex); _forgetMs = ms; }

    /** 
     * It was muted for noise.
     * @returns What is known about it now (this time included)
     */
    Entry heard(const std::string& name, uint64_t nowMs) {
        std::lock_guard<std::mutex> g(_mutex);
        _clean(nowMs);
        Entry& e = _entries[_key(name)];
        // (one that is only here because it is blocked starts again)
        if (e.strikes && nowMs - e.lastMs > _forgetMs)
            e.strikes = e.behind = 0;
        e.name = name;
        e.strikes++;
        e.lastMs = nowMs;
        return e;
    }

    void setBehind(const std::string& name, unsigned behind) {
        std::lock_guard<std::mutex> g(_mutex);
        auto it = _entries.find(_key(name));
        if (it != _entries.end() && behind > it->second.behind)
            it->second.behind = behind;
    }

    void block(const std::string& name, uint64_t untilMs) {
        std::lock_guard<std::mutex> g(_mutex);
        Entry& e = _entries[_key(name)];
        e.name = name;
        e.blockedUntilMs = untilMs;
    }

    /** @returns How long it is still blocked (ms), 0 if it isn't */
    uint64_t blockedMs(const std::string& name, uint64_t nowMs) const {
        std::lock_guard<std::mutex> g(_mutex);
        auto it = _entries.find(_key(name));
        return it == _entries.end() || it->second.blockedUntilMs <= nowMs ? 0 : 
            it->second.blockedUntilMs - nowMs;
    }

    /** Forgets its noise and its block. @returns false if there was nothing */
    bool forget(const std::string& name) {
        std::lock_guard<std::mutex> g(_mutex);
        return _entries.erase(_key(name)) > 0;
    }

    unsigned forgetAll() {
        std::lock_guard<std::mutex> g(_mutex);
        const unsigned n = (unsigned)_entries.size();
        _entries.clear();
        return n;
    }

    std::vector<Entry> all(uint64_t nowMs) {
        std::lock_guard<std::mutex> g(_mutex);
        _clean(nowMs);
        std::vector<Entry> r;
        for (const auto& e : _entries)
            r.push_back(e.second);
        return r;
    }

    /** "1 minute", "60 minutes" (rounded up) */
    static std::string minutes(uint64_t ms) {
        const uint64_t m = (ms + 59999) / 60000;
        return std::to_string(m) + (m == 1 ? " minute" : " minutes");
    }

    /** 
     * The "noise" command: nothing (who is known), or "unblock <node>|all".
     * @param words What comes after "noise"
     */
    std::string command(const std::vector<std::string>& words, bool canChange, uint64_t nowMs) {
        if (words.empty()) {
            const auto entries = all(nowMs);
            if (entries.empty())
                return "No node has sent noise lately, and none is blocked.\n";
            std::string r;
            for (const Entry& e : entries) {
                r += e.name + ": noise " + std::to_string(e.strikes) + (e.strikes == 1 ? " time" : " times") +
                    ", the last " + minutes(nowMs - e.lastMs) + " ago";
                if (e.blockedUntilMs > nowMs)
                    r += ", blocked for " + minutes(e.blockedUntilMs - nowMs) + " more";
                r += "\n";
            }
            return r;
        }
        if (words.size() != 2 || words[0] != "unblock")
            return "Usage: noise, or noise unblock <node>|all\n";
        if (!canChange)
            return "This can't be changed through a socket that anyone can write to "
                "(see AMP_CONTROL_SOCKET_MODE).\n";
        if (words[1] == "all")
            return "Noise and blocks forgotten for " + std::to_string(forgetAll()) + " node(s).\n";
        return forget(words[1]) ? words[1] + ": its noise is forgotten, and it may connect.\n" :
            words[1] + " isn't blocked, and has no noise counted.\n";
    }

private:

    static std::string _key(std::string s) {
        for (char& c : s)
            if (c >= 'a' && c <= 'z')
                c -= 'a' - 'A';
        return s;
    }

    void _clean(uint64_t nowMs) {
        for (auto it = _entries.begin(); it != _entries.end(); ) {
            const Entry& e = it->second;
            if (e.blockedUntilMs <= nowMs && nowMs - e.lastMs > _forgetMs)
                it = _entries.erase(it);
            else
                ++it;
        }
    }

    mutable std::mutex _mutex;
    std::map<std::string, Entry> _entries;
    uint64_t _forgetMs = 60 * 60 * 1000;
};

    }
}
