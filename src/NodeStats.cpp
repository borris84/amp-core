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
#include <curl/curl.h>

#include <cstdlib>

#include <nlohmann/json.hpp>

#include "kc1fsz-tools/Log.h"

#include "NodeStats.h"

using namespace std;
using json = nlohmann::json;

namespace kc1fsz {

// (the API's answer is a few KB; anything much bigger isn't it)
static const size_t MAX_BODY = 256 * 1024;

static size_t writeCallback(void* contents, size_t size, size_t nmemb, void* userp) {
    string* s = (string*)userp;
    const size_t n = size * nmemb;
    if (s->size() + n > MAX_BODY)
        // Returning a short count makes curl fail the transfer
        return 0;
    s->append((const char*)contents, n);
    return n;
}

// A number that the API may give as a string ("1797039919") or a number
static bool number(const json& j, long& out) {
    if (j.is_number_integer()) {
        out = j.get<long>();
        return true;
    }
    if (j.is_string()) {
        const string s = j.get<string>();
        if (s.empty() || s.find_first_not_of("0123456789") != string::npos || s.size() > 18)
            return false;
        out = atol(s.c_str());
        return true;
    }
    return false;
}

NodeStats::Info NodeStats::parse(const string& body, time_t now, unsigned maxAgeSec) {
    Info r;
    json doc;
    try {
        doc = json::parse(body);
    } catch (json::exception&) {
        // (a web page: the node isn't known, or too many questions)
        r.why = "not an answer from the stats API";
        return r;
    }
    if (!doc.is_object() || !doc.contains("stats") || !doc["stats"].is_object() ||
        !doc["stats"].contains("data") || !doc["stats"]["data"].is_object()) {
        r.why = "no stats for the node";
        return r;
    }
    const json& d = doc["stats"]["data"];
    long t = 0;
    if (!d.contains("time") || !number(d["time"], t)) {
        r.why = "no time in its stats";
        return r;
    }
    r.ageSec = (long)now - t;
    if (r.ageSec < -300 || r.ageSec > (long)maxAgeSec) {
        r.why = "its stats are " + to_string(r.ageSec / 60) + " min old";
        return r;
    }
    if (!d.contains("apprptvers") || !d["apprptvers"].is_string() ||
        d["apprptvers"].get<string>().empty()) {
        r.why = "no version in its stats";
        return r;
    }
    string v = d["apprptvers"].get<string>();
    // (only what can be said: no control characters, and not too long)
    string clean;
    for (char c : v)
        if ((unsigned char)c >= 0x20 && c != 0x7f)
            clean += c;
    if (clean.size() > 60)
        clean.resize(60);
    r.version = clean;
    r.reporting = true;
    return r;
}

NodeStats::Info NodeStats::fetch(Log& log, const string& apiUrl, const string& node,
    unsigned timeoutMs, unsigned maxAgeSec) {

    Info r;
    if (node.empty() || node.find_first_not_of("0123456789") != string::npos) {
        r.why = "not a node number";
        return r;
    }
    CURL* curl = curl_easy_init();
    if (!curl) {
        r.why = "curl_easy_init failed";
        return r;
    }
    string body;
    const string url = apiUrl + node;
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, (long)timeoutMs);
    // (the API refuses some libraries' default names)
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "asl-parrot");
    // Compressed, as ASL asks for (whatever this libcurl can undo)
    curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, writeCallback);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &body);
    // (cache the CA cert bundle in memory for a week)
    curl_easy_setopt(curl, CURLOPT_CA_CACHE_TIMEOUT, 604800L);
    const CURLcode res = curl_easy_perform(curl);
    long httpCode = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpCode);
    curl_easy_cleanup(curl);
    if (res != CURLE_OK) {
        r.why = string("the stats API didn't answer (") + curl_easy_strerror(res) + ")";
        return r;
    }
    if (httpCode != 200) {
        r.why = "the stats API said " + to_string(httpCode);
        return r;
    }
    return parse(body, time(0), maxAgeSec);
}

}
