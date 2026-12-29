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

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <ctime>
#include <mutex>
#include <string>
#include <vector>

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

    /** One connected node. */
    struct Link {
        std::string name;
        // The ASL mode letter: T (transceive), R (receive only/monitor), 
        // C (connecting)
        char mode = 'T';
        // The node is transmitting to us right now
        bool keyed = false;
        // Where it is (empty if not known)
        std::string ip;
        unsigned port = 0;
        // We made the call
        bool outbound = false;
        // Times (time(), 0 if never)
        time_t connectedAt = 0;
        time_t keyAt = 0;
        time_t unkeyAt = 0;
        unsigned channel = 0;
        bool app = false;
        // A permanent link (it is redialed if it drops)
        bool permanent = false;
        // Who the far end says is talking (talker ID), if it says
        std::string talker;
        // A trunk call to another hub, and the channel it carries (0: the main one)
        bool trunk = false;
        unsigned trunkChannel = 0;
        // Muted for an RX timeout
        bool timedOut = false;
        // ASL's tools (the manager) aren't told that it transmits, nor when it last did
        bool hideKeyed = false;
        // Not heard in the main channel during a broadcast
        bool broadcastMuted = false;
        // Not heard until it stops transmitting, because it sent DTMF
        bool dtmfMuted = false;
        // The same for noise, or it is being told so
        bool noiseMuted = false;
        // The nodes it is bridging to us (warned, about to be dropped), if any
        std::string bridging;
        // What it says is linked to it (its "L" list: "T2000,R2001")
        std::string report;
        bool operator==(const Link& o) const { 
            return name == o.name && mode == o.mode && keyed == o.keyed && ip == o.ip &&
                port == o.port && outbound == o.outbound && connectedAt == o.connectedAt &&
                keyAt == o.keyAt && unkeyAt == o.unkeyAt && channel == o.channel && 
                app == o.app && permanent == o.permanent && talker == o.talker &&
                trunk == o.trunk && trunkChannel == o.trunkChannel && timedOut == o.timedOut &&
                broadcastMuted == o.broadcastMuted && dtmfMuted == o.dtmfMuted && noiseMuted == o.noiseMuted &&
                bridging == o.bridging && report == o.report && hideKeyed == o.hideKeyed; }
    };

    /**
     * What the node is doing right now, for the local status commands (the
     * things that ASL shows as RPT_* variables). The Bridge refreshes this 
     * every audio tick.
     */
    /** A node in a channel, here or on another hub (shared channels). */
    struct ChannelMember {
        std::string node;
        // The hub it is on (empty: this one)
        std::string hub;
        std::string talker;
        bool operator==(const ChannelMember& o) const {
            return node == o.node && hub == o.hub && talker == o.talker; }
    };
    struct ChannelInfo {
        unsigned channel = 0;
        std::vector<ChannelMember> members;
        bool operator==(const ChannelInfo& o) const { 
            return channel == o.channel && members == o.members; }
    };

    struct NodeStatus {
        // Any connection is transmitting to us
        bool rxKeyed = false;
        // We are transmitting to any connection
        bool txKeyed = false;
        std::vector<Link> links;
        bool parrotMode = false;
        bool timeoutTimer = false;
        // Who is in each channel that has anyone in it, network-wide (only
        // when channels are on)
        std::vector<ChannelInfo> channels;
        bool operator==(const NodeStatus& o) const {
            return rxKeyed == o.rxKeyed && txKeyed == o.txKeyed && links == o.links &&
                parrotMode == o.parrotMode && timeoutTimer == o.timeoutTimer && channels == o.channels; }
    };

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
        // Since local midnight
        uint32_t dailyKeyups;
        uint32_t dailyKerchunks;
        uint64_t dailyTxMs;
        uint32_t dailyExecdCommands;
    };

    /** A call started transmitting. */
    void keyup(time_t now) {
        _totalKeyups++;
        _dailyKeyups++;
        _keyedCalls++;
        _lastKeyEdge = (int64_t)now;
        _keyEventSeq++;
    }

    /** Time a call has been transmitting (added as it goes, not at the end). */
    void addTxMs(uint64_t ms) { _totalTxMs += ms; _dailyTxMs += ms; }

    /** A call stopped transmitting after a transmission of durationMs. */
    void unkey(time_t now, uint64_t durationMs) {
        if (durationMs < KERCHUNK_MAX_MS) {
            _totalKerchunks++;
            _dailyKerchunks++;
        }
        if (_keyedCalls > 0)
            _keyedCalls--;
        _lastKeyEdge = (int64_t)now;
        _keyEventSeq++;
    }

    void addTimeout() { _timeouts++; }
    void addExecdCommand(const char* command = "") { 
        _totalExecdCommands++; 
        _dailyExecdCommands++;
        if (command && command[0]) {
            std::lock_guard<std::mutex> g(_nodeMutex);
            _lastCommand = command;
        }
    }

    /**
     * Starts the "today" counters over when the (local) day has changed. 
     * Call this about once a second.
     * @param dayStamp Anything that changes when the day does, ex: 
     *   year * 1000 + day of year.
     */
    void rollDay(int dayStamp) {
        const int prev = _dayStamp.exchange(dayStamp);
        if (prev != 0 && prev != dayStamp) {
            _dailyKeyups = 0;
            _dailyKerchunks = 0;
            _dailyTxMs = 0;
            _dailyExecdCommands = 0;
        }
    }

    std::string getLastCommand() const {
        std::lock_guard<std::mutex> g(_nodeMutex);
        return _lastCommand;
    }

    /**
     * The node's own number, for programs that only learn it from their 
     * configuration while they run.
     */
    void setNodeNumber(const std::string& node) {
        std::lock_guard<std::mutex> g(_nodeMutex);
        _nodeNumber = node;
    }

    std::string getNodeNumber() const {
        std::lock_guard<std::mutex> g(_nodeMutex);
        return _nodeNumber;
    }

    void setNodeStatus(const NodeStatus& s) {
        std::lock_guard<std::mutex> g(_nodeMutex);
        _status = s;
    }

    NodeStatus getNodeStatus() const {
        std::lock_guard<std::mutex> g(_nodeMutex);
        return _status;
    }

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
        s.dailyKeyups = _dailyKeyups;
        s.dailyKerchunks = _dailyKerchunks;
        s.dailyTxMs = _dailyTxMs;
        s.dailyExecdCommands = _dailyExecdCommands;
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
    std::atomic<uint32_t> _dailyKeyups { 0 };
    std::atomic<uint32_t> _dailyKerchunks { 0 };
    std::atomic<uint64_t> _dailyTxMs { 0 };
    std::atomic<uint32_t> _dailyExecdCommands { 0 };
    std::atomic<int> _dayStamp { 0 };
    mutable std::mutex _nodeMutex;
    std::string _nodeList;
    std::string _lastCommand;
    std::string _nodeNumber;
    NodeStatus _status;
};

    }
}
