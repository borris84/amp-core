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
#include <filesystem>
#include <cstring>
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <cstdio>
#include <fstream>
#include <sys/stat.h>

#include <curl/curl.h>

#include "kc1fsz-tools/Log.h"

#include "FileRefresher.h"

#ifdef _WIN32
#include "cacerts.h"
#endif

using namespace std;

namespace kc1fsz {
    namespace amp {

void FileRefresher::start(const Config& config) {
    stop();
    _config = config;
    // (for tests: the first wait after a failure, in seconds)
    if (const char* s = getenv("AMP_FETCH_FIRST_RETRY_SEC"))
        if (atoi(s) > 0)
            _config.firstRetrySec = (unsigned)atoi(s);
    // (the loader says what it read; a file that's there and can't be used is 
    // said here)
    struct stat st;
    if (_config.load && !_config.load(_config.path) && stat(_config.path.c_str(), &st) == 0) {
        ifstream f(_config.path, ios::binary);
        string head(200, 0);
        f.read(&head[0], head.size());
        head.resize((size_t)f.gcount());
        _log.error("%s: %s isn't a %s (%s)", _config.name.c_str(), _config.path.c_str(),
            _config.what.c_str(), _describe("", head).c_str());
    }
    if (_config.url.empty())
        return;
    _log.info("%s: fetched from %s", _config.name.c_str(), _config.url.c_str());
    _running = true;
    _thread = thread([this]() { _run(); });
}

void FileRefresher::stop() {
    _running = false;
    if (_thread.joinable())
        _thread.join();
}

string FileRefresher::_describe(const string& contentType, const string& body) {
    // (a log line is at most 127 characters)
    string s;
    bool space = false;
    for (char c : body) {
        if (s.size() >= 40)
            break;
        if (isspace((unsigned char)c) || !isprint((unsigned char)c))
            space = !s.empty();
        else {
            if (space)
                s += ' ';
            space = false;
            s += c;
        }
    }
    if (body.size() > 40)
        s += "...";
    string type = contentType.substr(0, contentType.find(';'));
    if (body.empty())
        return type.empty() ? "nothing" : type + ", empty";
    return (type.empty() ? "it starts " : type + ": ") + s;
}

static size_t writeTo(void* data, size_t size, size_t n, void* user) {
    static_cast<string*>(user)->append(static_cast<char*>(data), size * n);
    return size * n;
}

bool FileRefresher::_fetch(string& err) {
    CURL* curl = curl_easy_init();
    if (!curl) {
        err = "no curl";
        return false;
    }
    string body;
    curl_easy_setopt(curl, CURLOPT_URL, _config.url.c_str());
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, writeTo);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &body);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 120L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, _config.userAgent.c_str());
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
#ifdef _WIN32
    // (Windows has no file of these that curl can use)
    struct curl_blob blob;
    blob.data = curl_cacerts;
    blob.len = strlen((const char*)curl_cacerts);
    blob.flags = CURL_BLOB_COPY;
    curl_easy_setopt(curl, CURLOPT_CAINFO_BLOB, &blob);
#endif
    const CURLcode rc = curl_easy_perform(curl);
    long code = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
    char* ct = nullptr;
    curl_easy_getinfo(curl, CURLINFO_CONTENT_TYPE, &ct);
    const string contentType = ct ? ct : "";
    curl_easy_cleanup(curl);
    if (rc != CURLE_OK) {
        err = curl_easy_strerror(rc);
        return false;
    }
    if (code != 200) {
        err = "HTTP " + to_string(code) + " (" + _describe(contentType, body) + ")";
        return false;
    }
    if (_config.looksRight && !_config.looksRight(body)) {
        // (ex: a web page from a site that turns away servers)
        err = "not a " + _config.what + " (" + _describe(contentType, body) + ")";
        return false;
    }
    const string tmp = _config.path + ".tmp";
    {
        ofstream f(tmp, ios::binary);
        f << body;
        if (!f.good()) {
            err = "can't write " + tmp;
            return false;
        }
    }
    // (rename() doesn't replace a file on Windows)
    error_code ec;
    filesystem::rename(tmp, _config.path, ec);
    if (ec) {
        err = "can't replace " + _config.path;
        return false;
    }
    if (_config.load && !_config.load(_config.path)) {
        err = "can't read " + _config.path;
        return false;
    }
    return true;
}

void FileRefresher::_run() {
    unsigned waitSec = _config.firstDelaySec;
    unsigned retry = max(1u, min(_config.firstRetrySec, _config.retrySec));
    while (_running) {
        for (unsigned i = 0; i < waitSec * 10 && _running; i++)
            this_thread::sleep_for(chrono::milliseconds(100));
        if (!_running)
            break;
        string err;
        if (_fetch(err)) {
            waitSec = _config.refreshSec;
            retry = max(1u, min(_config.firstRetrySec, _config.retrySec));
        } else {
            waitSec = retry;
            retry = min(retry * 2, _config.retrySec);
            // (a log line is at most 127 characters: the URL was said at the start)
            const string again = waitSec < 120 ? to_string(waitSec) + " s" : 
                to_string((waitSec + 59) / 60) + " min";
            _log.info("%s not fetched: %s; again in %s", _config.name.c_str(), err.c_str(),
                again.c_str());
        }
    }
}

    }
}
