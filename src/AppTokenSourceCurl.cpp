/**
 * Copyright (C) 2026, Bruce MacKinnon KC1FSZ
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
#include <cstring>
#include <random>
#include <string>

#include <curl/curl.h>
#include <nlohmann/json.hpp>

#include "kc1fsz-tools/Log.h"
#include "kc1fsz-tools/raiiholder.h"

#include "AppTokenSourceCurl.h"

#ifdef _WIN32
// The xxd-generated resource which was downloaded from the Curl website
// at build time.
#include "cacerts.h"
#endif

using namespace std;
using json = nlohmann::json;

namespace kc1fsz {

static const char* USER_AGENT = "ampersand-appauth/1.0";
// The response is a small JSON document
static const size_t MAX_RESPONSE_SIZE = 4096;
// ASL002: at most one token request a second for a client ID
static const auto MIN_SPACING = chrono::milliseconds(1100);

static size_t writeCallback(char* contents, size_t size, size_t nmemb, void* userp) {
    string* s = (string*)userp;
    size_t total = size * nmemb;
    if (s->size() + total > MAX_RESPONSE_SIZE)
        return 0;
    s->append(contents, total);
    return total;
}

AppTokenSourceCurl::AppTokenSourceCurl(Log& log)
:   _log(log),
    _url(DEFAULT_URL) {
    _thread = std::thread(&AppTokenSourceCurl::_worker, this);
}

AppTokenSourceCurl::~AppTokenSourceCurl() {
    {
        lock_guard<mutex> g(_lock);
        _stop = true;
    }
    _cv.notify_all();
    if (_thread.joinable())
        _thread.join();
}

void AppTokenSourceCurl::configure(const string& callsign, const string& password,
    const string& clientId, const string& url) {
    lock_guard<mutex> g(_lock);
    _callsign.clear();
    for (char c : callsign)
        if (!isspace((unsigned char)c))
            _callsign += (char)toupper((unsigned char)c);
    _password = password;
    _clientId = clientId;
    _url = url.empty() ? DEFAULT_URL : url;
}

string AppTokenSourceCurl::newClientId() {
    random_device rd;
    mt19937_64 gen(((uint64_t)rd() << 32) ^ rd());
    uniform_int_distribution<unsigned> d(0, 15);
    const char* hex = "0123456789abcdef";
    string s;
    for (int i = 0; i < 36; i++) {
        if (i == 8 || i == 13 || i == 18 || i == 23)
            s += '-';
        // Version 4, and the variant bits (8, 9, a or b)
        else if (i == 14)
            s += '4';
        else if (i == 19)
            s += hex[8 + (d(gen) & 3)];
        else
            s += hex[d(gen)];
    }
    return s;
}

bool AppTokenSourceCurl::validClientId(const string& id) {
    if (id.size() != 36)
        return false;
    for (unsigned i = 0; i < 36; i++) {
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (id[i] != '-')
                return false;
        }
        else if (!isxdigit((unsigned char)id[i]))
            return false;
    }
    return true;
}

bool AppTokenSourceCurl::requestToken(unsigned requestId) {
    {
        lock_guard<mutex> g(_lock);
        _pruneStale();
        if (_results.size() >= MAX_OUTSTANDING)
            return false;
        Result r;
        r.created = chrono::steady_clock::now();
        _results[requestId] = r;
        _queue.push_back(requestId);
    }
    _cv.notify_one();
    return true;
}

AppTokenSource::Status AppTokenSourceCurl::getToken(unsigned requestId, string& tokenOrWhy) {
    lock_guard<mutex> g(_lock);
    auto it = _results.find(requestId);
    if (it == _results.end()) {
        tokenOrWhy = "the request was lost";
        return Status::FAILED;
    }
    const Status st = it->second.status;
    if (st != Status::PENDING) {
        tokenOrWhy = it->second.tokenOrWhy;
        _results.erase(it);
    }
    return st;
}

void AppTokenSourceCurl::cancel(unsigned requestId) {
    lock_guard<mutex> g(_lock);
    _results.erase(requestId);
    for (auto it = _queue.begin(); it != _queue.end(); it++) {
        if (*it == requestId) {
            _queue.erase(it);
            break;
        }
    }
}

void AppTokenSourceCurl::_pruneStale() {
    const auto cutoff = chrono::steady_clock::now() - chrono::seconds(60);
    for (auto it = _results.begin(); it != _results.end(); ) {
        if (it->second.created < cutoff)
            it = _results.erase(it);
        else
            it++;
    }
}

void AppTokenSourceCurl::_worker() {
    while (true) {
        unsigned id;
        {
            unique_lock<mutex> g(_lock);
            _cv.wait(g, [this] { return _stop || !_queue.empty(); });
            if (_stop)
                return;
            // At most one a second (ASL002's limit for a client ID)
            const auto next = _lastRequest + MIN_SPACING;
            if (chrono::steady_clock::now() < next) {
                _cv.wait_until(g, next, [this] { return _stop; });
                if (_stop)
                    return;
                if (_queue.empty())
                    continue;
            }
            id = _queue.front();
            _queue.pop_front();
            _lastRequest = chrono::steady_clock::now();
        }

        string tokenOrWhy;
        const bool ok = _request(id, tokenOrWhy);

        {
            lock_guard<mutex> g(_lock);
            auto it = _results.find(id);
            // (it could have been cancelled meanwhile)
            if (it != _results.end()) {
                it->second.status = ok ? Status::OK : Status::FAILED;
                it->second.tokenOrWhy = tokenOrWhy;
            }
        }
    }
}

bool AppTokenSourceCurl::_request(unsigned requestId, string& tokenOrWhy) {

    string callsign, password, clientId, url;
    {
        lock_guard<mutex> g(_lock);
        callsign = _callsign;
        password = _password;
        clientId = _clientId;
        url = _url;
    }
    if (callsign.empty() || password.empty()) {
        tokenOrWhy = "no call sign or password";
        return false;
    }
    if (!validClientId(clientId)) {
        tokenOrWhy = "no client ID";
        return false;
    }

    CURL* curl = curl_easy_init();
    if (!curl) {
        tokenOrWhy = "curl didn't start";
        return false;
    }
    raiiholder<CURL> curlHolder(curl, [](CURL* c) { curl_easy_cleanup(c); });

    const string body = json{
        { "username", callsign }, { "password", password },
        { "client-id", clientId }, { "request-id", to_string(requestId) }
    }.dump();
    string response;

    struct curl_slist* headers = curl_slist_append(nullptr, "Content-Type: application/json");
    raiiholder<curl_slist> headersHolder(headers, [](curl_slist* h) { curl_slist_free_all(h); });

    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, USER_AGENT);
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body.c_str());
    curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, (long)body.size());
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, writeCallback);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 0L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 4L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 8L);
#ifdef _WIN32
    struct curl_blob blob;
    blob.data = curl_cacerts;
    blob.len = strlen((const char*)curl_cacerts);
    blob.flags = CURL_BLOB_COPY;
    curl_easy_setopt(curl, CURLOPT_CAINFO_BLOB, &blob);
#endif
    curl_easy_setopt(curl, CURLOPT_CA_CACHE_TIMEOUT, 604800L);

    const CURLcode res = curl_easy_perform(curl);
    if (res != CURLE_OK) {
        tokenOrWhy = string("can't reach AllStarLink (") + curl_easy_strerror(res) + ")";
        return false;
    }
    long httpCode = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpCode);
    if (httpCode == 429) {
        tokenOrWhy = "too many requests, try again in a while";
        return false;
    }
    if (httpCode != 200) {
        tokenOrWhy = "AllStarLink answered HTTP " + to_string(httpCode);
        return false;
    }

    // { "status": true, "auth-token": "<sha256 hex>", "request-id": "..." }
    try {
        const json j = json::parse(response);
        if (j.is_object() && j.contains("status") && j["status"].is_boolean() &&
            j["status"].get<bool>() && j.contains("auth-token") && j["auth-token"].is_string()) {
            const string token = j["auth-token"].get<string>();
            // (it goes into TOKEN/CALLSIGN: no slash, nothing odd, at most 64)
            bool clean = !token.empty() && token.size() <= 64;
            for (char c : token)
                clean &= isalnum((unsigned char)c) != 0;
            if (clean) {
                tokenOrWhy = token;
                return true;
            }
            tokenOrWhy = "AllStarLink's token isn't usable";
            return false;
        }
    } catch (const std::exception&) {
        tokenOrWhy = "AllStarLink's answer isn't JSON";
        return false;
    }
    tokenOrWhy = "AllStarLink didn't accept the call sign and password "
        "(the account must be active, with its call sign validated)";
    return false;
}

}
