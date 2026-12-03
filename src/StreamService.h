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
#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "StreamMixer.h"
#include "Mp3Stream.h"

namespace kc1fsz {

class Log;

    namespace amp {

/**
 * Sets up and runs the Icecast streams for a program: the mixer that sits 
 * on the Bridge, and any number of independent MP3 streams (so that a
 * Broadcastify feed at 16 kbps/8 kHz and a high quality feed to your own
 * server can run at the same time).
 *
 * Each stream is configured by environment variables numbered from 1 to 
 * MAX_STREAMS (AMP_ICECAST_<n>_<NAME>). A stream is on if it has a HOST:
 *
 *   HOST         server name or address
 *   PORT         default 8000
 *   MOUNT        default /stream
 *   USER         default source (Broadcastify gives you one)
 *   PASSWORD     required
 *   PROTOCOL     HTTP (default, Icecast 2.4+), XAUDIOCAST or ICY
 *   TLS          ON/OFF, default OFF
 *   RATE         48000 (default), 16000 or 8000
 *   CHANNELS     1 (default) or 2
 *   BITRATE      kbps, default 64
 *   NAME, DESCRIPTION, GENRE, URL, PUBLIC (ON/OFF)
 *
 * Example, Broadcastify plus a local server:
 *   AMP_ICECAST_1_HOST=audio1.broadcastify.com  AMP_ICECAST_1_MOUNT=/abc123
 *   AMP_ICECAST_1_PASSWORD=...  AMP_ICECAST_1_RATE=8000  
 *   AMP_ICECAST_1_BITRATE=16  AMP_ICECAST_1_CHANNELS=1
 *   AMP_ICECAST_2_HOST=icecast.example.com  AMP_ICECAST_2_MOUNT=/node.mp3
 *   AMP_ICECAST_2_PASSWORD=...  AMP_ICECAST_2_BITRATE=128  
 *   AMP_ICECAST_2_CHANNELS=2
 */
class StreamService {
public:

    static constexpr unsigned MAX_STREAMS = 8;

    using Getenv = std::function<const char*(const char* name)>;

    /**
     * Reads the settings. Problems are described in errors (a stream with a 
     * problem is skipped, the others still run).
     *
     * @param defaultName The stream name to use when NAME isn't given.
     */
    static std::vector<Mp3StreamConfig> parseConfig(const Getenv& env, 
        const std::string& defaultName, std::vector<std::string>& errors);

    StreamService(Log& log);
    ~StreamService();

    /**
     * Reads the environment and starts the streams.
     * @returns The number of streams started, which is zero when nothing 
     *   is configured.
     */
    unsigned configureFromEnv(const std::string& defaultName);

    /** The same, with the settings looked up through env (ex: a node's own prefix). */
    unsigned configureFromEnv(const std::string& defaultName, const Getenv& env);

    unsigned configure(const std::vector<Mp3StreamConfig>& configs);

    /** Give this to Bridge::setTap(). */
    BridgeTap* tap() { return &_mixer; }

    StreamMixer& mixer() { return _mixer; }

    unsigned getStreamCount() const { return _streams.size(); }
    const Mp3Stream& getStream(unsigned i) const { return *_streams.at(i); }

    void stop();

private:

    Log& _log;
    StreamMixer _mixer;
    std::vector<std::unique_ptr<Mp3Stream>> _streams;
};

    }
}
