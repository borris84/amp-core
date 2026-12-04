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
#include <curl/curl.h>

#include <nlohmann/json.hpp>

#include "ElevenLabsTTS.h"

using namespace std;

namespace kc1fsz {
    namespace amp {

static size_t appendTo(void* data, size_t size, size_t n, void* user) {
    static_cast<string*>(user)->append(static_cast<char*>(data), size * n);
    return size * n;
}

bool ElevenLabsTTS::synthesize(const string& text, vector<int16_t>& pcm, bool& cached, string& err) {
    cached = false;
    if (!configured()) {
        err = "no API key or voice";
        return false;
    }
    auto hit = _cache.find(text);
    if (hit != _cache.end()) {
        pcm = hit->second;
        cached = true;
        return true;
    }
    CURL* curl = curl_easy_init();
    if (!curl) {
        err = "no curl";
        return false;
    }
    const string url = _config.url + "/v1/text-to-speech/" + _config.voiceId + "?output_format=pcm_48000";
    nlohmann::json body;
    body["text"] = text;
    body["model_id"] = _config.model;
    const string bodyStr = body.dump();
    const string keyHeader = "xi-api-key: " + _config.apiKey;
    curl_slist* headers = nullptr;
    headers = curl_slist_append(headers, keyHeader.c_str());
    headers = curl_slist_append(headers, "Content-Type: application/json");
    string reply;
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, bodyStr.c_str());
    curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, (long)bodyStr.size());
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, appendTo);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &reply);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, _config.timeoutSec);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "ampersand");
    const CURLcode rc = curl_easy_perform(curl);
    long code = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
    curl_slist_free_all(headers);
    curl_easy_cleanup(curl);
    if (rc != CURLE_OK) {
        err = curl_easy_strerror(rc);
        return false;
    }
    if (code != 200) {
        // (the reason is in the body, ex: {"detail": {"status": "invalid_api_key", ...}})
        string r;
        for (char c : reply.substr(0, 300))
            r += isprint((unsigned char)c) ? c : ' ';
        err = "HTTP " + to_string(code) + (r.empty() ? "" : ": " + r);
        return false;
    }
    // 16-bit little-endian mono
    const size_t n = reply.size() / 2;
    if (n == 0) {
        err = "no audio in the reply";
        return false;
    }
    pcm.resize(n);
    for (size_t i = 0; i < n; i++)
        pcm[i] = (int16_t)((uint8_t)reply[2 * i] | ((uint8_t)reply[2 * i + 1] << 8));
    _cache[text] = pcm;
    _order.push_back(text);
    while (_order.size() > CACHE_MAX) {
        _cache.erase(_order.front());
        _order.pop_front();
    }
    return true;
}

    }
}
