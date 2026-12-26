/**
 * Copyright (C) 2025, Bruce MacKinnon KC1FSZ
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

#include <curl/curl.h>
#include <string>

#include "kc1fsz-tools/fixedstring.h"

#include "Runnable2.h"
#include "StatsCounters.h"

namespace kc1fsz {

class Log;
class Clock;

/**
 * How often key/unkey reports may go out. The stats server takes 60 of them per
 * node in 5 minutes, answers 429 to the rest, and an address that keeps getting
 * 429s is blocked for 10 minutes. So: a burst of BURST, then one per REFILL_MS
 * (never more than 55 in 5 minutes), and none for a while after a 429.
 */
class KeyReportPacer {
public:

    static constexpr unsigned BURST = 25;
    static constexpr uint32_t REFILL_MS = 10 * 1000;
    // The shortest wait after a 429, whatever Retry-After says, and the longest
    static constexpr uint32_t MIN_HOLD_MS = 60 * 1000;
    static constexpr uint32_t MAX_HOLD_MS = 15 * 60 * 1000;

    /** @returns true if a report may go out now (and counts it). */
    bool take(uint32_t nowMs);

    /** The server said 429 (retryAfterSec: 0 if it didn't say for how long). */
    void refused(uint32_t nowMs, long retryAfterSec);

private:

    // (differences of uint32_t, so that the clock can wrap)
    unsigned _tokens = BURST;
    uint32_t _refillMs = 0;
    uint32_t _holdStartMs = 0;
    uint32_t _holdMs = 0;
};

class StatsTask : public Runnable2 {
public:

    StatsTask(Log& log, Clock& clock, const char* version);

    /**
     * NOTE: This function can be called at any time. The updates will take effect
     * in the next polling cycle.
     * 
     * @param statsServerUrl The URL of the ASL stats server.
     */
    void configure(const char* statsServerUrl, const char* nodeNumber);

    /**
     * @param nodeList A comma-separated string of the nodes that this node
     * is directly connected to.
     */
    void setNodeList(const char* nodeList) { _nodeList = nodeList; }

    /**
     * The activity counters (keyups, TX time, etc.) and the connected node
     * list. They are read here from a different thread than the one that 
     * updates them. If these are set then they provide the node list too.
     */
    void setCounters(const amp::StatsCounters* counters) { _counters = counters; }

    /**
     * @param ms How often the full report is sent. ASL's own default is 60 
     * seconds (30 minimum), this one 180.
     */
    void setIntervalMs(uint32_t ms) { _intervalMs = ms; }

    /**
     * Builds the query string for the periodic report, in the form that 
     * app_rpt uses.
     *
     * @param txMs Total TX time in ms (reported in seconds).
     */
    static std::string formatReport(const char* url, const char* node, 
        time_t now, unsigned seq, const char* nodes, const char* version, 
        long uptimeSec, const amp::StatsCounters::Snapshot& s);

    /**
     * Builds the short report sent right after a key/unkey event.
     */
    static std::string formatKeyReport(const char* url, const char* node,
        time_t now, unsigned seq, const amp::StatsCounters::Snapshot& s);

    // ----- Runnable -----------------------------------------------------------

    void quarterSecTick();
    void tenSecTick();

private:

    void _doStats();
    /**
     * @param retryAfterSec Set to what the server's Retry-After says (0: nothing)
     * @returns The HTTP status, or 0 if there was no answer.
     */
    long _post(const std::string& url, long* retryAfterSec = nullptr);

    static size_t _writeCallback(void* contents, size_t size, size_t nmemb, void* userp);
    void _writeCallback2(const char* contents, size_t size);

    Log& _log;
    Clock& _clock;
    fixedstring _version;
    const time_t _startTime;
    fixedstring _url;
    fixedstring _nodeNumber;
    std::string _nodeList;
    const amp::StatsCounters* _counters = nullptr;
    uint32_t _lastKeyEventSeq = 0;
    uint32_t _lastKeyPostMs = 0;
    KeyReportPacer _keyPacer;

    // Here is were we accumulate the received data
    static const unsigned RESULT_AREA_SIZE = 128;
    unsigned _resultAreaLen = 0;
    char _resultArea[RESULT_AREA_SIZE];

    uint32_t _intervalMs;
    uint32_t _lastAttemptMs = 0;
    uint32_t _lastSuccessMs = 0;

    unsigned _seqCounter = 1;
};

}
