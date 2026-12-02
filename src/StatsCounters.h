/**
 * Copyright (C) 2026, Ampersand project contributors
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

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <ctime>
#include <mutex>
#include <string>

namespace kc1fsz {
    namespace amp {

/**
 * The counters that the ASL stats post reports (the same ones app_rpt keeps).
 * The audio thread updates them and the stats thread reads them.
 *
 * Everything is counted per Bridge call, not in real time: if two callers 
 * each transmit for 10 seconds at the same time then the transmit time goes up 
 * by 20 seconds, and the keyups by 2.
 *
 * - keyup: a call starts sending us audio.
 * - TX time: how long a call sends us audio (first to last frame).
 * - kerchunk: a transmission shorter than KERCHUNK_MAX_MS.
 * - timeout: a call ended because it hit the time limit (the parrot session
 *   limit).
 * - exec'd command: a DTMF command that was carried out.
 * - keyed: any call is transmitting right now.
 * - key time: seconds since the last time a call keyed or unkeyed.
 */
class StatsCounters {
public:

    static constexpr unsigned KERCHUNK_MAX_MS = 500;

    struct Snapshot {
        uint32_t totalKeyups;
        uint32_t totalKerchunks;
        // Milliseconds
        uint64_t totalTxMs;
        uint32_t timeouts;
        uint32_t totalExecdCommands;
        bool keyed;
        // Seconds since the last key/unkey (0 if there never was one)
        uint32_t keyTimeSec;
        // Goes up on every key/unkey so that a poster can tell something happened
        uint32_t keyEventSeq;
    };

    /** A call started transmitting. */
    void keyup(time_t now) {
        _totalKeyups++;
        _keyedCalls++;
        _lastKeyEdge = (int64_t)now;
        _keyEventSeq++;
    }

    /** Time a call has been transmitting (added as it goes, not at the end). */
    void addTxMs(uint64_t ms) { _totalTxMs += ms; }

    /** A call stopped transmitting after a transmission of durationMs. */
    void unkey(time_t now, uint64_t durationMs) {
        if (durationMs < KERCHUNK_MAX_MS)
            _totalKerchunks++;
        if (_keyedCalls > 0)
            _keyedCalls--;
        _lastKeyEdge = (int64_t)now;
        _keyEventSeq++;
    }

    void addTimeout() { _timeouts++; }
    void addExecdCommand() { _totalExecdCommands++; }

    Snapshot snapshot(time_t now) const {
        Snapshot s;
        s.totalKeyups = _totalKeyups;
        s.totalKerchunks = _totalKerchunks;
        s.totalTxMs = _totalTxMs;
        s.timeouts = _timeouts;
        s.totalExecdCommands = _totalExecdCommands;
        s.keyed = _keyedCalls > 0;
        const int64_t last = _lastKeyEdge;
        s.keyTimeSec = last ? (uint32_t)std::max<int64_t>(0, (int64_t)now - last) : 0;
        s.keyEventSeq = _keyEventSeq;
        return s;
    }

    /**
     * The nodes that are connected, as the stats server wants them: 
     * comma-separated with a mode letter in front (ex: "T1234,T5678"). 
     */
    void setNodeList(const std::string& list) {
        std::lock_guard<std::mutex> g(_nodeMutex);
        _nodeList = list;
    }

    std::string getNodeList() const {
        std::lock_guard<std::mutex> g(_nodeMutex);
        return _nodeList;
    }

private:

    std::atomic<uint32_t> _totalKeyups { 0 };
    std::atomic<uint32_t> _totalKerchunks { 0 };
    std::atomic<uint64_t> _totalTxMs { 0 };
    std::atomic<uint32_t> _timeouts { 0 };
    std::atomic<uint32_t> _totalExecdCommands { 0 };
    std::atomic<uint32_t> _keyedCalls { 0 };
    std::atomic<int64_t> _lastKeyEdge { 0 };
    std::atomic<uint32_t> _keyEventSeq { 0 };
    mutable std::mutex _nodeMutex;
    std::string _nodeList;
};

    }
}
