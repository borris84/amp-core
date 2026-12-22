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
#pragma once

#include <string>
#include <deque>
#include <map>
#include <mutex>
#include <condition_variable>
#include <thread>
#include <chrono>

#include "LineIAX2.h"

namespace kc1fsz {

class Log;

/**
 * Gets AllStarLink App Authentication (ASL002) tokens from the ASL API, for
 * calls made as an app (LineIAX2::setAppLogin()): a POST of the account's call
 * sign, password and this installation's client ID to
 * https://api.allstarlink.org/v1/appauth/request. The HTTP calls are made on a
 * thread of its own, one at a time and at most one a second (the API's limit
 * for a client ID).
 *
 * See: https://github.com/AllStarLink/Standards/blob/main/ASL002-App_Authentication.md
 */
class AppTokenSourceCurl : public AppTokenSource {
public:

    static constexpr const char* DEFAULT_URL =
        "https://api.allstarlink.org/v1/appauth/request";

    AppTokenSourceCurl(Log& log);
    ~AppTokenSourceCurl();

    AppTokenSourceCurl(const AppTokenSourceCurl&) = delete;
    AppTokenSourceCurl& operator=(const AppTokenSourceCurl&) = delete;

    /**
     * The account and where to ask. Can be called again (ex: the configuration
     * changed); requests waiting use the new settings.
     * @param url Empty: the default.
     */
    void configure(const std::string& callsign, const std::string& password,
        const std::string& clientId, const std::string& url);

    /** A new UUIDv4, for an installation's client ID (made once and kept). */
    static std::string newClientId();
    /** @returns true if it is a UUID (8-4-4-4-12 hex digits). */
    static bool validClientId(const std::string& id);

    // ----- AppTokenSource ---------------------------------------------------

    virtual bool requestToken(unsigned requestId);
    virtual Status getToken(unsigned requestId, std::string& tokenOrWhy);
    virtual void cancel(unsigned requestId);

private:

    struct Result {
        Status status = Status::PENDING;
        std::string tokenOrWhy;
        std::chrono::steady_clock::time_point created;
    };

    void _pruneStale();
    void _worker();
    /** The (blocking) HTTP call. @returns true with the token, else why not. */
    bool _request(unsigned requestId, std::string& tokenOrWhy);

    static const unsigned MAX_OUTSTANDING = 16;

    Log& _log;

    std::mutex _lock;
    std::condition_variable _cv;
    std::string _callsign;
    std::string _password;
    std::string _clientId;
    std::string _url;
    std::deque<unsigned> _queue;
    std::map<unsigned, Result> _results;
    std::chrono::steady_clock::time_point _lastRequest;
    bool _stop = false;
    std::thread _thread;
};

}
