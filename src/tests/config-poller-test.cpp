/**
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
/*
 Tests of ConfigPoller: a change of only the audio processing.
 */
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <unistd.h>

#include "kc1fsz-tools/Log.h"

#include "ConfigPoller.h"

using namespace std;
using namespace kc1fsz::amp;
using json = nlohmann::json;

static int failures = 0;
#define CHECK(c) do { if (!(c)) { cout << "FAIL line " << __LINE__ << ": " #c << endl; failures++; } } while (0)

/** When only the audio settings change nothing else is set up again */
static void pollerTest() {
    kc1fsz::Log log([](const char*, const char*, const char*) { });
    const string fn = "/tmp/audio-processing-test-" + to_string(getpid()) + ".json";
    int sec = 0;
    auto put = [&](const json& j) {
        ofstream(fn) << j.dump();
        filesystem::last_write_time(fn, filesystem::file_time_type::clock::now() + chrono::seconds(++sec));
    };
    int all = 0, only = 0;
    json last;
    ConfigPoller poller(log, fn.c_str(), [&](const json&) { all++; });
    poller.setAudioCb([&](const json& cfg) { only++; last = cfg; });
    json j = { { "node", "1999" }, { "lastUpdateMs", 1 } };
    put(j); poller.oneSecTick();
    CHECK(all == 1 && only == 1);
    poller.oneSecTick();
    CHECK(all == 1 && only == 1);
    j["lastUpdateMs"] = 2;
    j["audio"] = { { "rx", { { "enabled", true } } } };
    put(j); poller.oneSecTick();
    CHECK(all == 1 && only == 2 && last["audio"]["rx"]["enabled"] == true && last["node"] == "1999");
    j["audioPresets"] = { { "Mine", json::object() } };
    put(j); poller.oneSecTick();
    CHECK(all == 1 && only == 3);
    j["node"] = "2000";
    put(j); poller.oneSecTick();
    CHECK(all == 2 && only == 4);
    filesystem::remove(fn);
}

int main(int, const char**) {
    pollerTest();
    cout << (failures ? "FAILED" : "Configuration poller tests passed") << endl;
    return failures ? 1 : 0;
}
