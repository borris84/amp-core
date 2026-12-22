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
#include <errno.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>

#include "kc1fsz-tools/Log.h"

#include "WavArchive.h"

using namespace std;

namespace kc1fsz {
    namespace amp {

// The size in the header is brought up to date this often (in bytes of audio), 
// so that a file is usable even if the program is killed in the middle of it
static const uint32_t HEADER_UPDATE_BYTES = 32000;

WavArchive::WavArchive(Log& log) 
:   _log(log) {
}

WavArchive::~WavArchive() {
    stop();
}

string WavArchive::sanitize(const string& label) {
    string r;
    for (char c : label)
        r += (isalnum((unsigned char)c) || c == '-' || c == '_') ? c : '_';
    if (r.empty())
        r = "unknown";
    return r;
}

string WavArchive::fileName(time_t t, const string& label) {
    struct tm tmv;
    localtime_r(&t, &tmv);
    char b[32];
    strftime(b, sizeof(b), "%Y-%m-%d-%H-%M-%S", &tmv);
    return string(b) + "-" + sanitize(label) + ".wav";
}

bool WavArchive::start(const string& dir, string& err) {
    if (_running)
        return true;
    if (dir.empty()) {
        err = "no folder";
        return false;
    }
    // Make the folder, and the ones above it, if they aren't there
    string path;
    for (size_t i = 0; i <= dir.size(); i++) {
        if (i == dir.size() || dir[i] == '/') {
#ifdef _WIN32
            if (!path.empty() && mkdir(path.c_str()) != 0 && errno != EEXIST) {
#else
            if (!path.empty() && mkdir(path.c_str(), 0755) != 0 && errno != EEXIST) {
#endif
                err = "can't make " + path + ": " + strerror(errno);
                return false;
            }
        }
        if (i < dir.size())
            path += dir[i];
    }
    struct stat st;
    if (stat(dir.c_str(), &st) != 0 || !S_ISDIR(st.st_mode)) {
        err = dir + " isn't a folder";
        return false;
    }
    if (access(dir.c_str(), W_OK) != 0) {
        err = "can't write to " + dir;
        return false;
    }
    _dir = dir;
    while (!_dir.empty() && _dir.back() == '/' && _dir.size() > 1)
        _dir.pop_back();
    _running = true;
    _thread = thread([this]() { _run(); });
    return true;
}

void WavArchive::stop() {
    if (!_running)
        return;
    _running = false;
    _cond.notify_all();
    if (_thread.joinable())
        _thread.join();
}

void WavArchive::_post(Command&& c) {
    if (!_running)
        return;
    {
        lock_guard<mutex> g(_mutex);
        _queue.push_back(std::move(c));
    }
    _cond.notify_one();
}

uint32_t WavArchive::open(const string& label, unsigned sampleRate) {
    if (!_running)
        return 0;
    Command c;
    c.kind = Command::OPEN;
    c.id = _nextId++;
    c.label = label;
    c.time = time(nullptr);
    c.rate = sampleRate;
    const uint32_t id = c.id;
    _post(std::move(c));
    return id;
}

void WavArchive::write(uint32_t id, const int16_t* pcm, unsigned samples) {
    if (id == 0)
        return;
    Command c;
    c.kind = Command::WRITE;
    c.id = id;
    c.pcm.assign(pcm, pcm + samples);
    _post(std::move(c));
}

void WavArchive::close(uint32_t id) {
    if (id == 0)
        return;
    Command c;
    c.kind = Command::CLOSE;
    c.id = id;
    _post(std::move(c));
}

void WavArchive::_run() {
    while (true) {
        Command c;
        {
            unique_lock<mutex> lk(_mutex);
            _cond.wait(lk, [this]() { return !_queue.empty() || !_running; });
            if (_queue.empty()) {
                // Stopping, and everything has been written
                break;
            }
            c = std::move(_queue.front());
            _queue.pop_front();
        }
        _handle(c);
    }
    for (auto& f : _files)
        _finish(f.second);
    _files.clear();
}

void WavArchive::_writeHeader(FILE* f, unsigned rate, uint32_t dataBytes) {
    auto put32 = [&](uint32_t v) { 
        const uint8_t b[4] = { (uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24) };
        fwrite(b, 1, 4, f); };
    auto put16 = [&](uint16_t v) { 
        const uint8_t b[2] = { (uint8_t)v, (uint8_t)(v >> 8) };
        fwrite(b, 1, 2, f); };
    fwrite("RIFF", 1, 4, f);
    put32(36 + dataBytes);
    fwrite("WAVEfmt ", 1, 8, f);
    put32(16);
    put16(1);            // PCM
    put16(1);            // mono
    put32(rate);
    put32(rate * 2);     // bytes per second
    put16(2);            // bytes per sample
    put16(16);
    fwrite("data", 1, 4, f);
    put32(dataBytes);
}

void WavArchive::_finish(File& f) {
    if (!f.f)
        return;
    fseek(f.f, 0, SEEK_SET);
    _writeHeader(f.f, f.rate, f.bytes);
    fclose(f.f);
    f.f = nullptr;
}

void WavArchive::_handle(const Command& c) {
    if (c.kind == Command::OPEN) {
        string base = _dir + "/" + fileName(c.time, c.label);
        string path = base;
        // The same node twice in the same second
        for (unsigned n = 2; n < 100; n++) {
            struct stat st;
            if (stat(path.c_str(), &st) != 0)
                break;
            path = base.substr(0, base.size() - 4) + "-" + to_string(n) + ".wav";
        }
        File f;
        f.rate = c.rate;
        f.path = path;
        f.f = fopen(path.c_str(), "wb");
        if (!f.f) {
            _log.error("Unable to open archive file %s: %s", path.c_str(), strerror(errno));
        } else {
            _writeHeader(f.f, f.rate, 0);
        }
        _files[c.id] = f;
    }
    else if (c.kind == Command::WRITE) {
        auto it = _files.find(c.id);
        if (it == _files.end() || !it->second.f)
            return;
        File& f = it->second;
        // Little-endian samples
        vector<uint8_t> b(c.pcm.size() * 2);
        for (size_t i = 0; i < c.pcm.size(); i++) {
            b[2 * i] = (uint8_t)(c.pcm[i] & 0xff);
            b[2 * i + 1] = (uint8_t)((c.pcm[i] >> 8) & 0xff);
        }
        if (fwrite(b.data(), 1, b.size(), f.f) != b.size()) {
            _log.error("Unable to write to archive file %s: %s", f.path.c_str(), strerror(errno));
            _finish(f);
            return;
        }
        f.bytes += b.size();
        // Out of the program's buffer, so little is lost if it's killed
        fflush(f.f);
        if (f.bytes - f.bytesAtLastHeader >= HEADER_UPDATE_BYTES) {
            fseek(f.f, 0, SEEK_SET);
            _writeHeader(f.f, f.rate, f.bytes);
            fseek(f.f, 0, SEEK_END);
            f.bytesAtLastHeader = f.bytes;
        }
    }
    else {
        auto it = _files.find(c.id);
        if (it == _files.end())
            return;
        _finish(it->second);
        _files.erase(it);
    }
}

    }
}
