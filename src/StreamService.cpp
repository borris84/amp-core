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
#include <cstdlib>
#include <cstring>

#include "kc1fsz-tools/Log.h"

#include "StreamService.h"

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
    // Fixed stereo positions for some nodes (ex: the spokes of a core hub)
    const char* positions = env("AMP_STREAM_POSITIONS");
    if (positions && positions[0]) {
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

    }
}
