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

#include <cstdlib>
#include <cstring>

#include "StreamService.h"

using namespace std;

namespace kc1fsz {
    namespace amp {

static string upper(string s) {
    for (auto& c : s)
        c = toupper((unsigned char)c);
    return s;
}

vector<Mp3StreamConfig> StreamService::parseConfig(const Getenv& env, 
    const string& defaultName, vector<string>& errors) {

    vector<Mp3StreamConfig> result;

    for (unsigned n = 1; n <= MAX_STREAMS; n++) {

        const string prefix = "AMP_ICECAST_" + to_string(n) + "_";
        auto get = [&](const char* name) -> string {
            const char* v = env((prefix + name).c_str());
            return v ? string(v) : string();
        };
        const string label = "Icecast " + to_string(n);

        if (get("HOST").empty())
            continue;

        Mp3StreamConfig c;
        c.label = label;
        c.host = get("HOST");
        bool bad = false;

        // Reads a number, leaving the default if it isn't set
        auto number = [&](const char* name, unsigned& target) {
            const string v = get(name);
            if (v.empty())
                return;
            char* end = nullptr;
            const long x = strtol(v.c_str(), &end, 10);
            if (*end != 0 || x <= 0 || x > 1000000) {
                errors.push_back(label + ": " + prefix + name + " is not valid: " + v);
                bad = true;
                return;
            }
            target = (unsigned)x;
        };
        auto flag = [&](const char* name, bool& target) {
            const string v = upper(get(name));
            if (v.empty())
                return;
            if (v == "ON" || v == "YES" || v == "TRUE" || v == "1")
                target = true;
            else if (v == "OFF" || v == "NO" || v == "FALSE" || v == "0")
                target = false;
            else {
                errors.push_back(label + ": " + prefix + name + " must be ON or OFF");
                bad = true;
            }
        };

        number("PORT", c.port);
        number("RATE", c.sampleRate);
        number("CHANNELS", c.channels);
        number("BITRATE", c.bitrateKbps);
        flag("TLS", c.tls);
        flag("PUBLIC", c.isPublic);
        if (!get("MOUNT").empty()) 
            c.mount = get("MOUNT");
        // Be forgiving about the leading slash
        if (!c.mount.empty() && c.mount[0] != '/')
            c.mount = "/" + c.mount;
        if (!get("USER").empty()) 
            c.user = get("USER");
        c.password = get("PASSWORD");
        if (!get("PROTOCOL").empty()) 
            c.protocol = upper(get("PROTOCOL"));
        c.name = get("NAME").empty() ? defaultName : get("NAME");
        c.description = get("DESCRIPTION");
        c.genre = get("GENRE");
        c.url = get("URL");

        if (c.port > 65535) {
            errors.push_back(label + ": port out of range");
            bad = true;
        }
        if (c.sampleRate != 48000 && c.sampleRate != 16000 && c.sampleRate != 8000) {
            errors.push_back(label + ": RATE must be 48000, 16000 or 8000");
            bad = true;
        }
        if (c.channels != 1 && c.channels != 2) {
            errors.push_back(label + ": CHANNELS must be 1 or 2");
            bad = true;
        }
        if (c.password.empty()) {
            errors.push_back(label + ": " + prefix + "PASSWORD is required");
            bad = true;
        }
        if (!bad)
            result.push_back(c);
    }
    return result;
}

    }
}
