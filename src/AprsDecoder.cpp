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
#include <cerrno>
#include <climits>
#include <csignal>
#include <cstdlib>
#include <cstring>

#include <fcntl.h>
#include <poll.h>
#include <sched.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

#include "kc1fsz-tools/Log.h"

#include "AprsDecoder.h"
#include "LogFile.h"
#include "ThreadUtil.h"

using namespace std;

namespace kc1fsz {
    namespace amp {

// Direwolves at the same time
#define MAX_STREAMS (32)
// Frames that wait for the thread (64 callers for 2 s)
#define MAX_FRAMES (6400)
// Audio that Direwolf hasn't taken yet: 10 s
#define MAX_AUDIO (10 * 96000)
// No audio for this long: the transmission is over
#define END_MS (100)
// The silence after it, so that the end of a packet gets through Direwolf's filters
#define TAIL_BYTES (96000 * 3 / 10)

const char* AprsDecoder::HEADER = "chan,utime,isotime,source,heard,level,error,dti,name,symbol,latitude,"
    "longitude,speed,course,altitude,frequency,offset,tone,system,status,telemetry,comment";

AprsDecoder::AprsDecoder(Log& log, shared_ptr<LogFile> file) 
:   _log(log), _file(file) {
}

AprsDecoder::~AprsDecoder() {
    stop();
}

bool AprsDecoder::start(const Config& cfg, string& err) {
    stop();
    _cfg = cfg;
    if (access(_cfg.program.c_str(), X_OK) != 0) {
        err = _cfg.program + " isn't there (apt install direwolf)";
        return false;
    }
    // One channel from a pipe, and nothing that needs a sound card or a port
    const char* dir = getenv("RUNTIME_DIRECTORY");
    string path = string(dir && dir[0] ? dir : "/tmp") + "/direwolf-XXXXXX";
    const int fd = mkstemp(path.data());
    const string conf = "ADEVICE stdin null\nACHANNELS 1\nCHANNEL 0\nMODEM 1200\nAGWPORT 0\nKISSPORT 0\n";
    const bool ok = fd >= 0 && write(fd, conf.data(), conf.size()) == (ssize_t)conf.size();
    if (!ok)
        err = "can't write " + path + ": " + strerror(errno);
    if (fd >= 0)
        close(fd);
    if (!ok)
        return false;
    _confPath = path;
    _failures = 0;
    _notBefore = Clock::time_point();
    _running = true;
    _thread = thread(&AprsDecoder::_run, this);
    return true;
}

void AprsDecoder::stop() {
    _running = false;
    if (_thread.joinable())
        _thread.join();
    if (!_confPath.empty())
        unlink(_confPath.c_str());
    _confPath.clear();
}

void AprsDecoder::callAudio(const void* call, const char* node, const int16_t* pcm) {
    if (!_running || _cfg.ignore.contains(node) || (!_cfg.only.empty() && !_cfg.only.contains(node)))
        return;
    lock_guard<mutex> l(_mutex);
    if (_frames.size() >= MAX_FRAMES)
        return;
    Frame& f = _frames.emplace_back();
    f.call = call;
    strncpy(f.node, node, sizeof(f.node) - 1);
    f.node[sizeof(f.node) - 1] = 0;
    memcpy(f.pcm, pcm, sizeof(f.pcm));
}

string AprsDecoder::logLine(const string& line, const string& node) {
    const size_t comma = line.find(',');
    if (comma == string::npos || comma == 0 || line.find_first_not_of("0123456789") != comma)
        return "";
    return node + line.substr(comma);
}

bool AprsDecoder::nextLine(string& text, string& line) {
    bool quoted = false;
    for (size_t i = 0; i < text.size(); i++) {
        if (text[i] == '"')
            quoted = !quoted;
        if (text[i] != '\n')
            continue;
        // (a quote that is never closed mustn't take the next packets with it: they start with 
        // the channel, which is always 0)
        if (quoted && text.compare(i + 1, 2, "0,") != 0) {
            if (i + 1 < text.size())
                continue;
            return false;
        }
        line.clear();
        for (char c : text.substr(0, i)) {
            if (c == '"')
                while (!line.empty() && line.back() == ' ')
                    line.pop_back();
            line += (unsigned char)c < ' ' ? ' ' : c;
        }
        if (quoted)
            line += '"';
        while (!line.empty() && line.back() == ' ')
            line.pop_back();
        text.erase(0, i + 1);
        return true;
    }
    return false;
}

string AprsDecoder::announcement(const string& text, const string& station, const string& node) {
    // (it came over the air: only what a call sign can have)
    auto spell = [](const string& s) {
        string r;
        for (unsigned char c : s.substr(0, 12)) {
            if (!isalnum(c) && c != '-')
                continue;
            r += r.empty() ? "" : " ";
            r += c == '-' ? string("dash") : string(1, (char)toupper(c));
        }
        return r;
    };
    string r;
    for (size_t i = 0; i < text.size(); ) {
        if (text.compare(i, 5, "$call") == 0) {
            r += spell(station);
            i += 5;
        } else if (text.compare(i, 5, "$node") == 0) {
            r += spell(node);
            i += 5;
        } else
            r += text[i++];
    }
    return r;
}

void AprsDecoder::_run() {
    setThreadName("amp-aprs");
    // The hub's own real-time priority isn't for this (nor for the Direwolves)
    sched_param normal = {};
    sched_setscheduler(0, SCHED_OTHER, &normal);
    // A Direwolf that has ended must not end the hub
    sigset_t pipe;
    sigemptyset(&pipe);
    sigaddset(&pipe, SIGPIPE);
    pthread_sigmask(SIG_BLOCK, &pipe, nullptr);

    vector<Frame> frames;
    while (_running) {
        this_thread::sleep_for(chrono::milliseconds(40));
        frames.clear();
        {
            lock_guard<mutex> l(_mutex);
            frames.swap(_frames);
        }
        const auto now = Clock::now();
        for (const Frame& f : frames) {
            Stream& s = _streams[f.call];
            if (s.node != f.node) {
                // Somebody else's call now
                _finish(s, true);
                s = Stream();
                s.node = f.node;
            }
            s.last = now;
            s.open = true;
            if (s.audio.size() < MAX_AUDIO)
                s.audio.append((const char*)f.pcm, sizeof(f.pcm));
        }
        for (auto i = _streams.begin(); i != _streams.end(); ) {
            Stream& s = i->second;
            if (s.open && now - s.last > chrono::milliseconds(END_MS)) {
                s.open = false;
                s.audio.append(TAIL_BYTES, 0);
            }
            if (s.pid == 0 && !s.audio.empty() && !_launch(s))
                s.audio.clear();
            if (s.pid != 0) {
                _write(s);
                if (!_read(s)) {
                    // (it only ends by itself when something is wrong)
                    _finish(s, true);
                    s.audio.clear();
                    if (now - s.started > chrono::minutes(1))
                        _failures = 0;
                    const unsigned waitSec = min(600u, 5u << min(_failures++, 7u));
                    _notBefore = now + chrono::seconds(waitSec);
                    _log.error("APRS: Direwolf for %s has ended, no new one for %u s", s.node.c_str(), waitSec);
                }
            }
            if (!s.open && now - s.last > chrono::milliseconds(_cfg.idleMs)) {
                _finish(s, true);
                i = _streams.erase(i);
            }
            else 
                ++i;
        }
    }
    for (auto& i : _streams)
        _finish(i.second, false);
    _streams.clear();
}

bool AprsDecoder::_launch(Stream& s) {
    if (Clock::now() < _notBefore)
        return false;
    unsigned n = 0;
    for (const auto& i : _streams)
        n += i.second.pid != 0;
    if (n >= MAX_STREAMS) {
        if (!_tooMany)
            _log.error("APRS: %u callers are being decoded already, %s isn't", n, s.node.c_str());
        _tooMany = true;
        return false;
    }
    _tooMany = false;

    int in[2], out[2];
    if (pipe2(in, O_CLOEXEC) != 0)
        return false;
    if (pipe2(out, O_CLOEXEC) != 0) {
        close(in[0]);
        close(in[1]);
        return false;
    }
    // Its log goes to file 3, which is our pipe
    const char* argv[] = { _cfg.program.c_str(), "-c", _confPath.c_str(), "-t", "0", "-q", "hd", 
        "-r", "48000", "-b", "16", "-n", "1", "-L", "/dev/fd/3", "-", nullptr };
    const pid_t pid = fork();
    if (pid == 0) {
        // (only what is safe after a fork of a program with threads. The copies are out of the way 
        // of 0 to 3, which could be the pipes' own numbers.)
        const int from = fcntl(in[0], F_DUPFD, 10), to = fcntl(out[1], F_DUPFD, 10);
        const int null = open("/dev/null", O_WRONLY);
        dup2(from, 0);
        dup2(null, 1);
        dup2(null, 2);
        dup2(to, 3);
        close_range(4, ~0U, 0);
        if (nice(5) == -1) { }
        const rlimit memory = { 256u << 20, 256u << 20 }, core = { 0, 0 };
        setrlimit(RLIMIT_AS, &memory);
        setrlimit(RLIMIT_CORE, &core);
        execv(argv[0], const_cast<char**>(argv));
        _exit(127);
    }
    close(in[0]);
    close(out[1]);
    if (pid < 0) {
        close(in[1]);
        close(out[0]);
        _log.error("APRS: Direwolf couldn't be started: %s", strerror(errno));
        _notBefore = Clock::now() + chrono::seconds(60);
        return false;
    }
    fcntl(in[1], F_SETFL, O_NONBLOCK);
    fcntl(out[0], F_SETFL, O_NONBLOCK);
    s.pid = pid;
    s.in = in[1];
    s.out = out[0];
    s.text.clear();
    s.started = Clock::now();
    return true;
}

void AprsDecoder::_write(Stream& s) {
    size_t at = 0;
    while (at < s.audio.size()) {
        const ssize_t n = write(s.in, s.audio.data() + at, s.audio.size() - at);
        if (n > 0)
            at += (size_t)n;
        else if (n < 0 && errno == EINTR)
            continue;
        else
            break;
    }
    // (whole samples stay whole: what is left goes on from there)
    s.audio.erase(0, at);
}

bool AprsDecoder::_read(Stream& s) {
    bool alive = true;
    char buf[4096];
    while (true) {
        const ssize_t n = read(s.out, buf, sizeof(buf));
        if (n > 0)
            s.text.append(buf, n);
        else if (n < 0 && errno == EINTR)
            continue;
        else {
            alive = n < 0 && errno == EAGAIN;
            break;
        }
    }
    for (string raw; nextLine(s.text, raw); ) {
        const string line = logLine(raw, s.node);
        if (line.empty())
            continue;
        _file->write(line);
        // (the fourth one is the station)
        size_t a = 0;
        for (int i = 0; i < 3 && a != string::npos; i++)
            a = line.find(',', a + 1);
        if (a == string::npos)
            continue;
        const string station = line.substr(a + 1, line.find(',', a + 1) - a - 1);
        _log.info("APRS: %s heard from %s", station.c_str(), s.node.c_str());
        if (!_cfg.heard)
            continue;
        const auto now = Clock::now();
        erase_if(_told, [this, now](const auto& t) { return now - t.second >= chrono::seconds(_cfg.againSec); });
        if (_told.emplace(station, now).second)
            _cfg.heard(station, s.node);
    }
    return alive;
}

/** @param wait For what it still has to say, for a moment */
void AprsDecoder::_finish(Stream& s, bool wait) {
    if (s.pid == 0)
        return;
    if (wait) {
        s.audio.append(TAIL_BYTES, 0);
        _write(s);
    }
    close(s.in);
    if (wait) {
        const auto due = Clock::now() + chrono::milliseconds(1000);
        while (_read(s) && Clock::now() < due) {
            pollfd p = { s.out, POLLIN, 0 };
            poll(&p, 1, 50);
        }
    }
    close(s.out);
    kill(s.pid, SIGKILL);
    while (waitpid(s.pid, nullptr, 0) < 0 && errno == EINTR) { }
    s.pid = 0;
    s.in = s.out = -1;
}

    }
}
