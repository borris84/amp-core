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

#include <ctime>
#include <map>
#include <mutex>
#include <string>

#include <nlohmann/json.hpp>

namespace kc1fsz {
    namespace amp {

/**
 * How the registration of each node of this program is doing: RegisterTask writes it, 
 * "rpt show registrations" and the node check read it (any thread).
 */
class RegistrationStatus {
public:

    struct Entry {
        // The registration server's URL
        std::string server;
        // 0: never
        time_t lastTry = 0;
        time_t lastGood = 0;
        // Of the last try
        bool ok = false;
        // What was wrong with it
        std::string error;
        // Where the server sees us, ex: 1.2.3.4:4569 (empty: it didn't say)
        std::string perceived;
        int refreshSec = 0;
    };

    static void set(const std::string& node, const Entry& e) { 
        std::lock_guard<std::mutex> lock(_mutex); _entries[node] = e; }
    static void remove(const std::string& node) { 
        std::lock_guard<std::mutex> lock(_mutex); _entries.erase(node); }
    static std::map<std::string, Entry> all() { 
        std::lock_guard<std::mutex> lock(_mutex); return _entries; }

    static nlohmann::json toJson() {
        nlohmann::json r = nlohmann::json::object();
        for (const auto& [node, e] : all())
            r[node] = { { "server", e.server }, { "lastTry", e.lastTry }, { "lastGood", e.lastGood },
                { "ok", e.ok }, { "error", e.error }, { "perceived", e.perceived }, 
                { "refresh", e.refreshSec } };
        return r;
    }

    static std::map<std::string, Entry> fromJson(const nlohmann::json& j) {
        std::map<std::string, Entry> r;
        for (const auto& [node, e] : j.items()) {
            Entry x;
            x.server = e.value("server", "");
            x.lastTry = e.value("lastTry", (time_t)0);
            x.lastGood = e.value("lastGood", (time_t)0);
            x.ok = e.value("ok", false);
            x.error = e.value("error", "");
            x.perceived = e.value("perceived", "");
            x.refreshSec = e.value("refresh", 0);
            r[node] = x;
        }
        return r;
    }

    /** The table of app_rpt's "rpt show registrations" */
    static std::string toText() {
        const auto list = all();
        auto row = [](const std::string& host, const std::string& user, const std::string& perceived, 
            const std::string& refresh, const std::string& state) {
            char b[512];
            snprintf(b, sizeof(b), "%-47s  %-10.10s  %-47.47s %8.8s %s\n", host.c_str(), user.c_str(),
                perceived.c_str(), refresh.c_str(), state.c_str());
            return std::string(b);
        };
        std::string r = row("Host", "Username", "Perceived", "Refresh", "State");
        for (const auto& [node, e] : list) {
            std::string host = e.server;
            if (const size_t p = host.find("://"); p != std::string::npos)
                host = host.substr(p + 3);
            r += row(host.substr(0, host.find('/')), node, e.perceived.empty() ? "<Unregistered>" : e.perceived,
                std::to_string(e.refreshSec), e.ok ? "Registered" : e.lastTry ? "Rejected or no answer" : "Unregistered");
        }
        return r + std::to_string(list.size()) + " HTTP registration" + (list.size() == 1 ? "" : "s") + ".\n";
    }

private:

    static inline std::mutex _mutex;
    static inline std::map<std::string, Entry> _entries;
};

    }
}
