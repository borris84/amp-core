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

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <thread>

namespace kc1fsz {

class Log;

    namespace amp {

struct Mp3StreamConfig {
    // Used in the log messages
    std::string label = "stream";
    std::string host;
    unsigned port = 8000;
    std::string mount = "/stream";
    std::string user = "source";
    std::string password;
    // HTTP (Icecast 2.4+, PUT), XAUDIOCAST (Icecast 2.x SOURCE) or ICY (Shoutcast)
    std::string protocol = "HTTP";
    bool tls = false;
    // The stream's format: 48000, 16000 or 8000, mono or stereo
    unsigned sampleRate = 48000;
    unsigned channels = 1;
    unsigned bitrateKbps = 64;
    // What the directory/players see
    std::string name;
    std::string description;
    std::string genre;
    std::string url;
    bool isPublic = false;
};

/**
 * Sends one MP3 stream to an Icecast server. Audio goes in from the audio 
 * thread, and a worker thread of our own does the resampling, encoding and 
 * network I/O so that nothing here can hold up the audio.
 *
 * The connection is kept up for as long as this object runs: if the server 
 * isn't there, or drops us, we retry with an increasing delay (to 30s) and 
 * say very little about it (one line when it goes down, one when it comes
 * back). Audio during an outage is dropped, not queued.
 */
class Mp3Stream {
public:

    static constexpr unsigned QUEUE_LIMIT_FRAMES = 250;

    Mp3Stream(Log& log, const Mp3StreamConfig& config);
    ~Mp3Stream();

    /**
     * Checks the settings and starts the worker thread. This returns true
     * even when the server isn't reachable yet.
     */
    bool start(std::string& err);

    void stop();

    /**
     * Called from the audio thread with 20ms of 48 kHz audio: 960 samples,
     * or 1920 interleaved samples for a stereo stream.
     */
    void pushFrame(const int16_t* pcm, unsigned frames);

    bool isConnected() const { return _connected; }
    uint64_t getBytesSent() const { return _bytesSent; }
    uint64_t getConnectCount() const { return _connectCount; }
    uint64_t getDroppedFrames() const { return _droppedFrames; }
    unsigned getActualBitrateKbps() const { return _actualKbps; }

private:

    using Frame = std::array<int16_t, 1920>;

    void _run();

    Log& _log;
    const Mp3StreamConfig _config;
    std::thread _thread;
    std::atomic<bool> _running { false };
    std::mutex _mutex;
    std::condition_variable _cond;
    std::deque<Frame> _queue;
    std::atomic<bool> _connected { false };
    std::atomic<uint64_t> _bytesSent { 0 };
    std::atomic<uint64_t> _connectCount { 0 };
    std::atomic<uint64_t> _droppedFrames { 0 };
    std::atomic<unsigned> _actualKbps { 0 };
};

    }
}
