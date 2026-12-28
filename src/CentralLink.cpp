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
#include <poll.h>

#include <chrono>
#include <cstring>

#include <curl/curl.h>
#include <nlohmann/json.hpp>

#include "kc1fsz-tools/Log.h"

#include "CentralLink.h"

using namespace std;
using json = nlohmann::json;

namespace kc1fsz {
    namespace amp {

static const unsigned STATUS_MIN_MS = 100;
static const unsigned PING_SEC = 15;
static const unsigned SILENT_SEC = 45;
static const unsigned REDIAL_MIN_SEC = 2;
static const unsigned REDIAL_MAX_SEC = 60;
static const size_t MAX_MESSAGE = 1 << 20;
// The most of a file sent in one message
static const size_t FETCH_MAX = 256 * 1024;

static uint64_t nowMs() {
    return chrono::duration_cast<chrono::milliseconds>(
        chrono::steady_clock::now().time_since_epoch()).count();
}

CentralLink::CentralLink(Log& log, const NodeCommands& commands, const StatsCounters& counters,
    const string& nodeNumber, const string& version)
:   _log(log), _commands(commands), _counters(counters), _nodeNumber(nodeNumber),
    _version(version), _startTime(time(nullptr)) {
}

CentralLink::~CentralLink() {
    stop();
}

string CentralLink::statusJson(const string& node, const StatsCounters::NodeStatus& st,
    time_t now) {
    json j;
    j["type"] = "status";
    j["node"] = node;
    j["time"] = (long long)now;
    j["rxKeyed"] = st.rxKeyed;
    j["txKeyed"] = st.txKeyed;
    j["calls"] = json::array();
    for (const auto& l : st.links) {
        json c;
        c["node"] = l.name;
        c["mode"] = string(1, l.mode);
        c["keyed"] = l.keyed;
        c["ip"] = l.ip;
        c["port"] = l.port;
        c["outbound"] = l.outbound;
        c["connectedAt"] = (long long)l.connectedAt;
        c["keyAt"] = (long long)l.keyAt;
        c["unkeyAt"] = (long long)l.unkeyAt;
        c["channel"] = l.channel;
        c["app"] = l.app;
        c["permanent"] = l.permanent;
        c["talker"] = l.talker;
        c["trunk"] = l.trunk;
        c["trunkChannel"] = l.trunkChannel;
        c["timedOut"] = l.timedOut;
        c["bridging"] = l.bridging;
        c["dtmfMuted"] = l.dtmfMuted;
        c["noiseMuted"] = l.noiseMuted;
        c["broadcastMuted"] = l.broadcastMuted;
        // The nodes behind it ("T2000,R2001")
        c["behind"] = l.report;
        j["calls"].push_back(c);
    }
    j["channels"] = json::array();
    for (const auto& ch : st.channels) {
        json c;
        c["channel"] = ch.channel;
        c["members"] = json::array();
        for (const auto& m : ch.members)
            c["members"].push_back({ { "node", m.node }, { "hub", m.hub.empty() ? node : m.hub }, 
                { "talker", m.talker }, { "here", m.hub.empty() } });
        j["channels"].push_back(c);
    }
    return j.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
}

bool CentralLink::start(const string& url, const string& token, const string& caFile,
    bool allowChanges, string& err) {
    stop();
    if (url.rfind("wss://", 0) != 0 && url.rfind("ws://", 0) != 0) {
        err = "the URL should start with wss:// (or ws:// for testing)";
        return false;
    }
    if (token.empty()) {
        err = "there is no token";
        return false;
    }
    // libcurl has to have WebSocket support (Debian 13's does)
    const curl_version_info_data* v = curl_version_info(CURLVERSION_NOW);
    bool ws = false;
    for (const char* const* p = v->protocols; p && *p; p++)
        if (strcmp(*p, url.rfind("wss", 0) == 0 ? "wss" : "ws") == 0)
            ws = true;
    if (!ws) {
        err = string("this libcurl (") + v->version + ") has no WebSocket support";
        return false;
    }
    _url = url;
    _token = token;
    _caFile = caFile;
    _allowChanges = allowChanges;
    if (url.rfind("ws://", 0) == 0)
        _log.info("Central: %s isn't encrypted (use wss:// except for testing)", url.c_str());
    _running = true;
    _thread = thread([this]() { _run(); });
    return true;
}

void CentralLink::stop() {
    _running = false;
    if (_thread.joinable())
        _thread.join();
}

void CentralLink::_run() {
    unsigned backoff = REDIAL_MIN_SEC;
    while (_running) {
        const uint64_t t0 = nowMs();
        const bool wasUp = _session();
        _connected = false;
        // A session that lasted a while starts the backoff again
        if (wasUp && nowMs() - t0 > 30000)
            backoff = REDIAL_MIN_SEC;
        for (unsigned i = 0; i < backoff * 10 && _running; i++)
            this_thread::sleep_for(chrono::milliseconds(100));
        backoff = std::min(REDIAL_MAX_SEC, backoff * 2);
    }
}

/**
 * One connection, from dialing to the end.
 * @returns True if it got connected.
 */
bool CentralLink::_session() {

    CURL* curl = curl_easy_init();
    if (!curl)
        return false;
    struct curl_slist* headers = nullptr;
    headers = curl_slist_append(headers, ("Authorization: Bearer " + _token).c_str());
    headers = curl_slist_append(headers, ("X-Amp-Node: " + _nodeNumber).c_str());
    curl_easy_setopt(curl, CURLOPT_URL, _url.c_str());
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_CONNECT_ONLY, 2L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 10L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    if (!_caFile.empty())
        curl_easy_setopt(curl, CURLOPT_CAINFO, _caFile.c_str());

    CURLcode rc = curl_easy_perform(curl);
    if (rc != CURLE_OK) {
        long httpCode = 0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpCode);
        if (httpCode == 401 || httpCode == 403)
            _log.error("Central: %s refused this node (check AMP_CENTRAL_TOKEN)", _url.c_str());
        else
            _log.info("Central: can't connect to %s: %s", _url.c_str(), curl_easy_strerror(rc));
        curl_slist_free_all(headers);
        curl_easy_cleanup(curl);
        return false;
    }
    curl_socket_t sock = CURL_SOCKET_BAD;
    curl_easy_getinfo(curl, CURLINFO_ACTIVESOCKET, &sock);

    auto sendFrame = [curl](const string& text, unsigned flags) {
        size_t off = 0;
        const uint64_t deadline = nowMs() + 10000;
        while (off < text.size()) {
            size_t sent = 0;
            CURLcode r = curl_ws_send(curl, text.data() + off, text.size() - off, &sent, 0, flags);
            if (r == CURLE_AGAIN) {
                if (nowMs() > deadline)
                    return false;
                this_thread::sleep_for(chrono::milliseconds(5));
                continue;
            }
            if (r != CURLE_OK)
                return false;
            off += sent;
            if (off < text.size() && sent == 0)
                this_thread::sleep_for(chrono::milliseconds(5));
        }
        return true;
    };
    auto send = [&](const string& text) { return sendFrame(text, CURLWS_TEXT); };

    _connected = true;
    _log.info("Central: connected to %s", _url.c_str());
    {
        json hello;
        hello["type"] = "hello";
        hello["node"] = _nodeNumber;
        hello["version"] = _version;
        hello["uptime"] = (long long)(time(nullptr) - _startTime);
        hello["allowChanges"] = _allowChanges;
        for (const auto& p : _helloParts)
            hello[p.first] = json::parse(p.second, nullptr, false);
        send(hello.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace));
    }

    string lastStatus;
    uint64_t lastStatusMs = 0, lastPingMs = nowMs(), lastRxMs = nowMs();
    string msg;
    bool ok = true;
    while (_running && ok) {
        // Status, when it changes
        const uint64_t now = nowMs();
        if (now - lastStatusMs >= STATUS_MIN_MS) {
            const auto st = _counters.getNodeStatus();
            // (the time isn't part of what counts as a change)
            string s = statusJson(_nodeNumber, st, 0);
            string listsInfo;
            if (_lists) {
                json l;
                l["fingerprint"] = _lists->fingerprint();
                l["nodePolicy"] = NodeLists::policyName(_lists->getNodePolicy());
                l["appPolicy"] = NodeLists::policyName(_lists->getAppPolicy());
                listsInfo = l.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
            }
            s += listsInfo;
            vector<string> parts;
            for (const auto& p : _statusParts) {
                parts.push_back(p.second());
                s += parts.back();
            }
            if (s != lastStatus) {
                lastStatus = s;
                json full = json::parse(statusJson(_nodeNumber, st, time(nullptr)));
                if (!listsInfo.empty())
                    full["lists"] = json::parse(listsInfo);
                for (size_t i = 0; i < _statusParts.size(); i++)
                    full[_statusParts[i].first] = json::parse(parts[i], nullptr, false);
                ok = send(full.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace));
            }
            lastStatusMs = now;
        }
        if (ok && now - lastPingMs >= PING_SEC * 1000) {
            ok = send("{\"type\":\"ping\"}");
            lastPingMs = now;
        }
        if (now - lastRxMs > SILENT_SEC * 1000) {
            _log.info("Central: nothing from the server for %u s", SILENT_SEC);
            break;
        }
        if (!ok)
            break;

        struct pollfd p = { (int)sock, POLLIN, 0 };
        poll(&p, 1, (int)STATUS_MIN_MS);

        // Everything that has arrived
        while (true) {
            char buf[4096];
            size_t got = 0;
            const struct curl_ws_frame* meta = nullptr;
            CURLcode r = curl_ws_recv(curl, buf, sizeof(buf), &got, &meta);
            if (r == CURLE_AGAIN)
                break;
            if (r != CURLE_OK) {
                if (r != CURLE_GOT_NOTHING)
                    _log.info("Central: connection lost (%s)", curl_easy_strerror(r));
                ok = false;
                break;
            }
            lastRxMs = nowMs();
            if (meta && (meta->flags & CURLWS_CLOSE)) {
                _log.info("Central: the server closed the connection");
                ok = false;
                break;
            }
            if (!meta || !(meta->flags & (CURLWS_TEXT | CURLWS_CONT)))
                // (pings are answered by libcurl)
                continue;
            msg.append(buf, got);
            if (msg.size() > MAX_MESSAGE) {
                ok = false;
                break;
            }
            if (meta->bytesleft > 0 || (meta->flags & CURLWS_CONT))
                continue;

            // A whole message
            try {
                json j = json::parse(msg);
                const string type = j.value("type", "");
                if (type == "cmd") {
                    const string line = j.value("line", "");
                    _log.info("Central: command \"%s\"", line.c_str());
                    json r;
                    r["type"] = "result";
                    r["id"] = j.contains("id") ? j["id"] : json(nullptr);
                    r["text"] = _commands.execute(line, _allowChanges);
                    ok = send(r.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace));
                }
                else if (type == "fetch") {
                    // Part of a file (an archive download, central asks for 
                    // each part in turn)
                    json h;
                    h["id"] = j.contains("id") ? j["id"] : json(nullptr);
                    const string file = j.value("file", "");
                    const uint64_t offset = j.value("offset", (uint64_t)0);
                    const size_t len = std::min<size_t>(j.value("len", (size_t)FETCH_MAX), FETCH_MAX);
                    string data, err;
                    uint64_t size = 0;
                    if (!_allowChanges)
                        err = "this node doesn't allow it (AMP_CENTRAL_WRITE=OFF)";
                    else if (!_fileReader)
                        err = "this node has no archive";
                    else if (_fileReader(file, offset, len, data, size, err)) {
                        h["offset"] = offset;
                        h["size"] = size;
                        h["eof"] = offset + data.size() >= size;
                        if (offset == 0)
                            _log.info("Central: sending %s (%llu bytes)", file.c_str(), 
                                (unsigned long long)size);
                    }
                    if (!err.empty()) {
                        h["error"] = err;
                        data.clear();
                    }
                    ok = sendFrame(h.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace) + "\n" + data, CURLWS_BINARY);
                }
            } catch (json::exception& ex) {
                _log.info("Central: a message that isn't JSON (%s)", ex.what());
            }
            msg.clear();
            if (!ok)
                break;
        }
    }

    _connected = false;
    curl_slist_free_all(headers);
    curl_easy_cleanup(curl);
    if (_running)
        _log.info("Central: disconnected from %s", _url.c_str());
    return true;
}

    }
}
