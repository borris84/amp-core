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
#include <iostream>
#include <cstring>
#include <algorithm>

#include "kc1fsz-tools/Log.h"
#include "kc1fsz-tools/Clock.h"

#include "StatsTask.h"

using namespace std;

namespace kc1fsz {

static const char* AST_CURL_USER_AGENT = "asterisk-libcurl-agent/1.0";

StatsTask::StatsTask(Log& log, Clock& clock, const char* version) 
:   _log(log),
    _clock(clock),
    _version(version),
    _startTime(time(0)),
    // Interval recommended by Jason N8EI on 20-Nov-2025
    _intervalMs(180 * 1000),
    _lastAttemptMs(0) { 
}

void StatsTask::configure(const char* url, const char* nodeNumber) {
    _url = url;
    _nodeNumber = nodeNumber;
}

// The most often that a key/unkey report goes out
static const uint32_t KEY_POST_MIN_INTERVAL_MS = 1000;

bool KeyReportPacer::take(uint32_t nowMs) {
    if (_holdMs != 0) {
        if (nowMs - _holdStartMs < _holdMs)
            return false;
        _holdMs = 0;
    }
    if (_tokens >= BURST) {
        // Full: the refill starts with this one
        _refillMs = nowMs;
    } else {
        const uint32_t n = (nowMs - _refillMs) / REFILL_MS;
        _refillMs += n * REFILL_MS;
        _tokens = std::min((uint32_t)BURST, _tokens + n);
        if (_tokens == BURST)
            _refillMs = nowMs;
    }
    if (_tokens == 0)
        return false;
    _tokens--;
    return true;
}

void KeyReportPacer::refused(uint32_t nowMs, long retryAfterSec) {
    const long maxSec = MAX_HOLD_MS / 1000;
    const uint32_t askedMs = (uint32_t)std::clamp(retryAfterSec, 0L, maxSec) * 1000;
    _holdStartMs = nowMs;
    _holdMs = std::max(MIN_HOLD_MS, askedMs);
    // One at a time from then on
    _tokens = 0;
    _refillMs = nowMs;
}

std::string StatsTask::formatReport(const char* url, const char* node, 
    time_t now, unsigned seq, const char* nodes, const char* version, 
    long uptimeSec, const amp::StatsCounters::Snapshot& s) {
    // The list of nodes is as long as the calls are many (about 8 characters
    // a call): the rest fits in 1 KB
    std::string msg(strlen(url) + strlen(nodes) + strlen(version) + strlen(node) + 1024, '\0');
    const int n = snprintf(msg.data(), msg.size(), 
        "%s?node=%s&time=%ld&seqno=%u&nodes=%s&apprptvers=%s&apprptuptime=%ld"
        "&totalkerchunks=%u&totalkeyups=%u&totaltxtime=%llu&timeouts=%u"
        "&totalexecdcommands=%u&keyed=%d&keytime=%u",
        url, node, (long)now, seq, nodes, version, uptimeSec,
        s.totalKerchunks, s.totalKeyups, (unsigned long long)(s.totalTxMs / 1000), 
        s.timeouts, s.totalExecdCommands, s.keyed ? 1 : 0, s.keyTimeSec);
    msg.resize(n > 0 ? std::min((size_t)n, msg.size() - 1) : 0);
    return msg;
}

std::string StatsTask::formatKeyReport(const char* url, const char* node,
    time_t now, unsigned seq, const amp::StatsCounters::Snapshot& s) {
    char msg[1024];
    snprintf(msg, sizeof(msg), "%s?node=%s&time=%ld&seqno=%u&keyed=%d&keytime=%u",
        url, node, (long)now, seq, s.keyed ? 1 : 0, s.keyTimeSec);
    return msg;
}

void StatsTask::quarterSecTick() {
    // Like app_rpt, a key or unkey is reported right away (but not more than 
    // once a second, and not more than the stats server takes: see 
    // KeyReportPacer). One that has to wait goes out later, with the key state 
    // as it is then.
    if (!_counters || _url.empty() || _nodeNumber.empty())
        return;
    const amp::StatsCounters::Snapshot s = _counters->snapshot(time(0));
    if (s.keyEventSeq == _lastKeyEventSeq)
        return;
    if (_lastKeyPostMs != 0 && !_clock.isPast(_lastKeyPostMs + KEY_POST_MIN_INTERVAL_MS))
        return;
    if (!_keyPacer.take(_clock.time()))
        return;
    _lastKeyPostMs = _clock.time();
    long retryAfterSec = 0;
    if (_post(formatKeyReport(_url.c_str(), _nodeNumber.c_str(), time(0), _seqCounter++, s),
        &retryAfterSec) == 429)
        // (tried again after the wait, or the next full report says it)
        _keyPacer.refused(_clock.time(), retryAfterSec);
    else
        _lastKeyEventSeq = s.keyEventSeq;
}

void StatsTask::tenSecTick() {
    if (_clock.isPast(_lastAttemptMs + _intervalMs)) {
        _lastAttemptMs = _clock.time();
        if (!_url.empty() && !_nodeNumber.empty())
            _doStats();
    }
}

void StatsTask::_doStats() {  
    
    amp::StatsCounters::Snapshot s = { 0 };
    std::string nodes = _nodeList;
    if (_counters) {
        s = _counters->snapshot(time(0));
        nodes = _counters->getNodeList();
        // This report includes the key state, so a key report isn't needed
        _lastKeyEventSeq = s.keyEventSeq;
    }
    _post(formatReport(_url.c_str(), _nodeNumber.c_str(), time(0), _seqCounter++,
        nodes.c_str(), _version.c_str(), time(0) - _startTime, s));
}

long StatsTask::_post(const std::string& msg, long* retryAfterSec) {

    CURL* curl = curl_easy_init();

    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    // Don't let a stats server that isn't answering hold up this thread
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 5L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 10L);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, AST_CURL_USER_AGENT);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, _writeCallback);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, this);
    curl_easy_setopt(curl, CURLOPT_URL, msg.c_str());    
    // cache the CA cert bundle in memory for a week 
    curl_easy_setopt(curl, CURLOPT_CA_CACHE_TIMEOUT, 604800L);

    _resultAreaLen = 0;
    _resultArea[0] = 0;
    long http_code = 0;
  
    CURLcode res = curl_easy_perform(curl);
    if (res != CURLE_OK) {
        _log.error("Registration failed (1) for %s", _nodeNumber.c_str());
    }
    else {
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http_code);
#if LIBCURL_VERSION_NUM >= 0x074200
        if (retryAfterSec) {
            curl_off_t wait = 0;
            if (curl_easy_getinfo(curl, CURLINFO_RETRY_AFTER, &wait) == CURLE_OK)
                *retryAfterSec = (long)wait;
        }
#endif
        char* r0 = strstr(_resultArea, "ok");
        if (http_code == 200 && r0 != 0) {
            _lastSuccessMs = _clock.time();
        }
        else {
            _log.info("Stats failed %ld: %s", http_code, _resultArea);
        }
    }

    curl_easy_cleanup(curl);
    return http_code;
}

// Callback function to handle received data
size_t StatsTask::_writeCallback(void* contents, size_t size, 
    size_t nmemb, void* userp) {
    size_t realsize = size * nmemb;
    ((StatsTask*)userp)->_writeCallback2((const char*)contents, realsize);
    return realsize;
}

void StatsTask::_writeCallback2(const char* contents, size_t size) {
    // Accumulate as much as we have room for
    for (unsigned i = 0; i < size && _resultAreaLen < RESULT_AREA_SIZE - 1; i++) {
        _resultArea[_resultAreaLen++] = contents[i];
    }
    // (not counted: there may be more to come)
    _resultArea[_resultAreaLen] = 0;
}

}
