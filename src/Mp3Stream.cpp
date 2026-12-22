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
#include <shout/shout.h>

#include <signal.h>
#include <chrono>
#include <cstring>
#include <mutex>
#include <vector>

#include "kc1fsz-tools/Log.h"

#include "Mp3Encoder.h"
#include "Mp3Stream.h"

using namespace std;

namespace kc1fsz {
    namespace amp {

static const unsigned MAX_RETRY_MS = 30000;
// A long outage gets a reminder this often (and no more)
static const unsigned REMINDER_MS = 10 * 60 * 1000;

static void shoutInitOnce() {
    static std::once_flag f;
    std::call_once(f, []() { 
        shout_init(); 
        // Writing to a server that has gone away would otherwise kill the program
        signal(SIGPIPE, SIG_IGN);
    });
}

Mp3Stream::Mp3Stream(Log& log, const Mp3StreamConfig& config)
:   _log(log),
    _config(config) {
}

Mp3Stream::~Mp3Stream() {
    stop();
}

bool Mp3Stream::start(std::string& err) {
    if (_running)
        return true;
    if (_config.host.empty()) {
        err = "no host";
        return false;
    }
    if (_config.password.empty()) {
        err = "no password";
        return false;
    }
    if (_config.protocol != "HTTP" && _config.protocol != "XAUDIOCAST" && 
        _config.protocol != "ICY") {
        err = "protocol must be HTTP, XAUDIOCAST or ICY";
        return false;
    }
    if (_config.mount.empty() || _config.mount[0] != '/') {
        err = "mount must start with /";
        return false;
    }
    // Make sure the encoder will take these settings
    Mp3Encoder test;
    if (!test.init(_config.sampleRate, _config.channels, _config.bitrateKbps, err))
        return false;
    _actualKbps = test.getActualBitrateKbps();
    if (_actualKbps != _config.bitrateKbps)
        _log.info("%s: %u kbps isn't available at %u Hz, using %u kbps", 
            _config.label.c_str(), _config.bitrateKbps, _config.sampleRate, 
            _actualKbps.load());
    shoutInitOnce();
    _running = true;
    _thread = std::thread([this]() { _run(); });
    return true;
}

void Mp3Stream::stop() {
    if (!_running)
        return;
    _running = false;
    _cond.notify_all();
    if (_thread.joinable())
        _thread.join();
    _connected = false;
}

void Mp3Stream::pushFrame(const int16_t* pcm, unsigned frames) {
    if (!_running)
        return;
    const unsigned n = frames * _config.channels;
    if (n > 1920)
        return;
    {
        std::lock_guard<std::mutex> g(_mutex);
        if (_queue.size() >= QUEUE_LIMIT_FRAMES) {
            _queue.pop_front();
            _droppedFrames++;
        }
        _queue.emplace_back();
        memcpy(_queue.back().data(), pcm, n * sizeof(int16_t));
    }
    _cond.notify_one();
}

static shout_t* openShout(const Mp3StreamConfig& c, unsigned kbps, string& err) {
    shout_t* s = shout_new();
    if (!s) {
        err = "out of memory";
        return nullptr;
    }
    int protocol = SHOUT_PROTOCOL_HTTP;
    if (c.protocol == "XAUDIOCAST")
        protocol = SHOUT_PROTOCOL_XAUDIOCAST;
    else if (c.protocol == "ICY")
        protocol = SHOUT_PROTOCOL_ICY;
    bool ok = 
        shout_set_host(s, c.host.c_str()) == SHOUTERR_SUCCESS &&
        shout_set_protocol(s, protocol) == SHOUTERR_SUCCESS &&
        shout_set_port(s, (unsigned short)c.port) == SHOUTERR_SUCCESS &&
        shout_set_password(s, c.password.c_str()) == SHOUTERR_SUCCESS &&
        shout_set_mount(s, c.mount.c_str()) == SHOUTERR_SUCCESS &&
        shout_set_user(s, c.user.c_str()) == SHOUTERR_SUCCESS &&
        shout_set_format(s, SHOUT_FORMAT_MP3) == SHOUTERR_SUCCESS &&
        shout_set_agent(s, "Ampersand") == SHOUTERR_SUCCESS &&
        shout_set_public(s, c.isPublic ? 1 : 0) == SHOUTERR_SUCCESS &&
        shout_set_tls(s, c.tls ? SHOUT_TLS_RFC2818 : SHOUT_TLS_DISABLED) == SHOUTERR_SUCCESS;
    if (ok && !c.name.empty())
        ok = shout_set_name(s, c.name.c_str()) == SHOUTERR_SUCCESS;
    if (ok && !c.description.empty())
        ok = shout_set_description(s, c.description.c_str()) == SHOUTERR_SUCCESS;
    if (ok && !c.genre.empty())
        ok = shout_set_genre(s, c.genre.c_str()) == SHOUTERR_SUCCESS;
    if (ok && !c.url.empty())
        ok = shout_set_url(s, c.url.c_str()) == SHOUTERR_SUCCESS;
    if (ok) {
        shout_set_audio_info(s, SHOUT_AI_BITRATE, to_string(kbps).c_str());
        shout_set_audio_info(s, SHOUT_AI_SAMPLERATE, to_string(c.sampleRate).c_str());
        shout_set_audio_info(s, SHOUT_AI_CHANNELS, to_string(c.channels).c_str());
    }
    if (!ok) {
        err = "invalid setting";
        shout_free(s);
        return nullptr;
    }
    if (shout_open(s) != SHOUTERR_SUCCESS) {
        err = shout_get_error(s);
        shout_free(s);
        return nullptr;
    }
    return s;
}

void Mp3Stream::_run() {

    using clock = std::chrono::steady_clock;
    const auto ms = [](clock::time_point t) {
        return (int64_t)std::chrono::duration_cast<std::chrono::milliseconds>(
            t.time_since_epoch()).count();
    };

    Mp3Encoder enc;
    string err;
    if (!enc.init(_config.sampleRate, _config.channels, _config.bitrateKbps, err)) {
        _log.error("%s: %s", _config.label.c_str(), err.c_str());
        return;
    }

    shout_t* shout = nullptr;
    vector<uint8_t> mp3;
    int64_t nextAttemptMs = 0;
    unsigned backoffMs = 1000;
    // For the "quiet" part: only say the first failure of an outage
    bool reportedOutage = false;
    int64_t lastReminderMs = 0;
    unsigned failures = 0;

    while (_running) {

        Frame frame;
        {
            std::unique_lock<std::mutex> lk(_mutex);
            _cond.wait_for(lk, std::chrono::milliseconds(200), 
                [this]() { return !_queue.empty() || !_running; });
            if (_queue.empty())
                continue;
            frame = _queue.front();
            _queue.pop_front();
        }

        // The encoder always runs so that its state stays warm
        mp3.clear();
        enc.encode(frame.data(), mp3);

        const int64_t nowMs = ms(clock::now());

        if (!shout && nowMs >= nextAttemptMs) {
            shout = openShout(_config, enc.getActualBitrateKbps(), err);
            if (shout) {
                _connected = true;
                _connectCount++;
                if (reportedOutage || _connectCount == 1)
                    _log.info("%s: connected to %s:%u%s", 
                        _config.label.c_str(), _config.host.c_str(), _config.port,
                        _config.mount.c_str());
                reportedOutage = false;
                failures = 0;
                backoffMs = 1000;
                // Start the stream on a clean MP3 frame
                enc.restart();
                mp3.clear();
            } else {
                failures++;
                if (!reportedOutage) {
                    _log.info("%s: can't connect (%s), will keep trying", 
                        _config.label.c_str(), err.c_str());
                    reportedOutage = true;
                    lastReminderMs = nowMs;
                } else if (nowMs - lastReminderMs > REMINDER_MS) {
                    _log.info("%s: still not connected after %u attempts (%s)", 
                        _config.label.c_str(), failures, err.c_str());
                    lastReminderMs = nowMs;
                }
                nextAttemptMs = nowMs + backoffMs;
                backoffMs = std::min(backoffMs * 2, MAX_RETRY_MS);
            }
        }

        if (shout && !mp3.empty()) {
            if (shout_send(shout, mp3.data(), mp3.size()) != SHOUTERR_SUCCESS) {
                _log.info("%s: connection lost (%s), will reconnect", 
                    _config.label.c_str(), shout_get_error(shout));
                reportedOutage = true;
                lastReminderMs = nowMs;
                shout_close(shout);
                shout_free(shout);
                shout = nullptr;
                _connected = false;
                nextAttemptMs = nowMs + 1000;
                backoffMs = 2000;
            } else {
                _bytesSent += mp3.size();
            }
        }
    }

    if (shout) {
        shout_close(shout);
        shout_free(shout);
    }
    _connected = false;
}

    }
}
