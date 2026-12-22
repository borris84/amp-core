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

#include "kc1fsz-tools/Log.h"

#include "StreamService.h"

#include <sys/stat.h>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>

#include <nlohmann/json.hpp>

using namespace std;

namespace kc1fsz {
    namespace amp {

StreamService::StreamService(Log& log) 
:   _log(log) {
}

StreamService::~StreamService() {
    stop();
}

unsigned StreamService::configureFromEnv(const string& defaultName) {
    return configureFromEnv(defaultName, [](const char* n) { return getenv(n); });
}

unsigned StreamService::configureFromEnv(const string& defaultName, const Getenv& env) {
    vector<string> errors;
    auto configs = parseConfig(env, defaultName, errors);
    for (const auto& e : errors)
        _log.error("%s", e.c_str());
    // Fixed stereo positions for some nodes (ex: the spokes of a core hub): the file
    // if it is there, otherwise AMP_STREAM_POSITIONS
    const char* positions = env("AMP_STREAM_POSITIONS");
    string ferr;
    std::ifstream probe(_posFile);
    if (!_posFile.empty() && probe.good()) {
        probe.close();
        lock_guard<mutex> g(_posMutex);
        if (_loadPositions(ferr)) {
            _log.info("Stereo positions fixed for %u node(s), from %s",
                (unsigned)_mixer.getPositions().size(), _posFile.c_str());
            if (positions && positions[0])
                _log.info("(AMP_STREAM_POSITIONS isn't used: %s is there)", _posFile.c_str());
        } else
            _log.error("Stereo positions not read: %s", ferr.c_str());
    }
    else if (positions && positions[0]) {
        vector<string> perr;
        auto pos = StreamMixer::parsePositions(positions, perr);
        for (const auto& e : perr)
            _log.error("AMP_STREAM_POSITIONS: %s", e.c_str());
        _mixer.setPositions(pos);
        if (!pos.empty())
            _log.info("Stereo positions fixed for %u node(s)", (unsigned)pos.size());
    }
    return configure(configs);
}

unsigned StreamService::configure(const vector<Mp3StreamConfig>& configs) {
    unsigned started = 0;
    for (const auto& c : configs) {
        auto s = make_unique<Mp3Stream>(_log, c);
        string err;
        if (!s->start(err)) {
            _log.error("%s: %s", c.label.c_str(), err.c_str());
            continue;
        }
        Mp3Stream* p = s.get();
        auto sink = [p](const int16_t* pcm, unsigned frames) { 
            p->pushFrame(pcm, frames); 
        };
        if (c.channels == 1)
            _mixer.addMonoSink(sink);
        else
            _mixer.addStereoSink(sink);
        _streams.push_back(std::move(s));
        started++;
        _log.info("%s: streaming to %s:%u%s, %u Hz %s, %u kbps MP3", 
            c.label.c_str(), c.host.c_str(), c.port, c.mount.c_str(), 
            c.sampleRate, c.channels == 1 ? "mono" : "stereo", 
            _streams.back()->getActualBitrateKbps());
    }
    return started;
}

void StreamService::stop() {
    for (auto& s : _streams)
        s->stop();
}


// ----- Fixed stereo positions, changed while running --------------------------------

string StreamService::formatPositions(const map<string, float>& positions) {
    string o;
    for (const auto& p : positions) {
        char b[48];
        snprintf(b, sizeof(b), "%s:%d", p.first.c_str(), (int)lrintf(p.second * 100.0f));
        o += (o.empty() ? "" : ",") + string(b);
    }
    return o;
}

string StreamService::_stamp(const string& path) {
    struct stat st;
    if (stat(path.c_str(), &st) != 0)
        return "";
    return to_string((long long)st.st_mtime) + "/" + to_string((long long)st.st_size);
}

// (with _posMutex held)
bool StreamService::_loadPositions(string& err) {
    std::ifstream f(_posFile);
    if (!f.is_open()) {
        err = "can't read " + _posFile;
        return false;
    }
    nlohmann::json j;
    try {
        j = nlohmann::json::parse(f);
    } catch (const std::exception& ex) {
        err = _posFile + " isn't valid: " + ex.what();
        return false;
    }
    map<string, float> pos;
    if (j.contains("positions") && j["positions"].is_object())
        for (auto it = j["positions"].begin(); it != j["positions"].end(); ++it) {
            if (!it.value().is_number() || it.value().get<double>() < -100 || it.value().get<double>() > 100) {
                err = _posFile + ": " + it.key() + " should be from -100 (left) to 100 (right)";
                return false;
            }
            pos[it.key()] = (float)(it.value().get<double>() / 100.0);
        }
    _mixer.setPositions(pos);
    _posStamp = _stamp(_posFile);
    return true;
}

// (with _posMutex held)
bool StreamService::_savePositions(const map<string, float>& positions, string& err) {
    if (_posFile.empty()) {
        err = "no file for the positions";
        return false;
    }
    nlohmann::json j;
    j["positions"] = nlohmann::json::object();
    for (const auto& p : positions)
        j["positions"][p.first] = (int)lrintf(p.second * 100.0f);
    const string tmp = _posFile + ".tmp";
    {
        std::ofstream f(tmp);
        f << j.dump(2, ' ', false, nlohmann::json::error_handler_t::replace) << "\n";
        if (!f.good()) {
            err = "can't write " + tmp;
            return false;
        }
    }
    if (rename(tmp.c_str(), _posFile.c_str()) != 0) {
        err = "can't replace " + _posFile;
        return false;
    }
    _posStamp = _stamp(_posFile);
    return true;
}

void StreamService::reloadPositionsIfChanged() {
    lock_guard<mutex> g(_posMutex);
    if (_posFile.empty())
        return;
    const string st = _stamp(_posFile);
    if (st.empty() || st == _posStamp)
        return;
    string err;
    if (_loadPositions(err))
        _log.info("Stereo positions read again from %s: %s", _posFile.c_str(),
            formatPositions(_mixer.getPositions()).c_str());
    else {
        // (not again until it changes)
        _posStamp = st;
        _log.error("Stereo positions not changed: %s", err.c_str());
    }
}

string StreamService::positionsCommand(const vector<string>& a, bool canChange) {
    lock_guard<mutex> g(_posMutex);
    map<string, float> pos = _mixer.getPositions();
    if (a.empty() || a[0] == "positions") {
        if (pos.empty())
            return "No fixed stereo positions (the others take the next free one)\n";
        string o = "Fixed stereo positions (-100 left, 100 right):\n";
        for (const auto& p : pos)
            o += "  " + p.first + " " + to_string((int)lrintf(p.second * 100.0f)) + "\n";
        return o;
    }
    if (a[0] != "position" || a.size() != 3)
        return "stream positions | stream position <node> <-100..100> | stream position <node> off\n";
    if (!canChange)
        return "The stereo positions can't be changed from here\n";
    const string& node = a[1];
    if (a[2] == "off") {
        if (!pos.erase(node))
            return node + " has no fixed position\n";
    } else {
        vector<string> errs;
        auto one = StreamMixer::parsePositions(node + ":" + a[2], errs);
        if (!errs.empty() || one.empty())
            return errs.empty() ? "Bad position\n" : errs[0] + "\n";
        pos[node] = one.begin()->second;
    }
    _mixer.setPositions(pos);
    string err;
    const bool saved = _savePositions(pos, err);
    _log.info("Stereo positions: %s", formatPositions(pos).c_str());
    return string(a[2] == "off" ? node + " takes the next free position now" :
        node + " is at " + a[2] + " now") + (saved ? "" : " (not saved: " + err + ")") + "\n";
}
    }
}
