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
#include <dirent.h>
#include <errno.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>

#include <nlohmann/json.hpp>

#include "kc1fsz-tools/Log.h"
#include "amp/Resampler.h"

#include "NodeArchive.h"
#include "WavArchive.h"

using namespace std;
using json = nlohmann::json;

namespace kc1fsz {
    namespace amp {

// -50 dBFS (RMS) on 16-bit samples: above this a caller is "heard"
static const double HEARD_MEAN_SQUARE = pow(32767.0 * pow(10.0, -50.0 / 20.0), 2);
// Quiet kept at the end of a transmission (the squelch tail)
static const unsigned TAIL_FRAMES = 300 / 20;
// The most frames waiting for the writer (60 s): more than that are dropped
static const size_t MAX_QUEUE = 3000;
static const unsigned FRAME = BLOCK_SIZE_48K;

NodeArchive::NodeArchive(Log& log)
:   _log(log) {
}

NodeArchive::~NodeArchive() {
    stop();
}

// ----- Settings -------------------------------------------------------------

bool NodeArchive::configFrom(const function<string(const string&)>& get,
    const string& node, Config& cfg, string& err) {
    cfg.node = node;
    auto upper = [](string s) { for (char& c : s) c = toupper((unsigned char)c); return s; };
    auto number = [&](const char* name, unsigned long long& out, unsigned long long lo,
        unsigned long long hi) {
        const string v = get(name);
        if (v.empty())
            return true;
        char* end = nullptr;
        const unsigned long long n = strtoull(v.c_str(), &end, 10);
        if (!end || *end != 0 || n < lo || n > hi) {
            err = string(name) + "=" + v + " should be a number from " + to_string(lo) +
                " to " + to_string(hi);
            return false;
        }
        out = n;
        return true;
    };
    const string policy = upper(get("ARCHIVE"));
    if (policy.empty() || policy == "OFF") cfg.policy = Policy::OFF;
    else if (policy == "ON") cfg.policy = Policy::ON;
    else if (policy == "NEVER") cfg.policy = Policy::NEVER;
    else { err = "ARCHIVE=" + policy + " should be ON, OFF or NEVER"; return false; }
    cfg.dir = get("ARCHIVE_DIR");
    if (cfg.dir.empty())
        cfg.dir = "/var/lib/amp-hub/recordings/" + node;
    const string mode = upper(get("ARCHIVE_MODE"));
    if (mode.empty() || mode == "TRANSMISSION") cfg.mode = Mode::TRANSMISSION;
    else if (mode == "CONTINUOUS") cfg.mode = Mode::CONTINUOUS;
    else { err = "ARCHIVE_MODE=" + mode + " should be TRANSMISSION or CONTINUOUS"; return false; }
    const string format = upper(get("ARCHIVE_FORMAT"));
    if (format.empty() || format == "NATIVE") cfg.format = Format::NATIVE;
    else if (format == "STEREO") cfg.format = Format::STEREO;
    else if (format == "8K" || format == "8000") cfg.format = Format::RATE_8K;
    else { err = "ARCHIVE_FORMAT=" + format + " should be NATIVE, STEREO or 8K"; return false; }
    const string rotate = upper(get("ARCHIVE_ROTATE"));
    if (rotate.empty() || rotate == "DAY") cfg.hourly = false;
    else if (rotate == "HOUR") cfg.hourly = true;
    else { err = "ARCHIVE_ROTATE=" + rotate + " should be DAY or HOUR"; return false; }
    unsigned long long v;
    v = cfg.hangMs; if (!number("ARCHIVE_HANG_MS", v, 300, 60000)) return false; cfg.hangMs = v;
    v = cfg.gapMs; if (!number("ARCHIVE_GAP_MS", v, 0, 10000)) return false; cfg.gapMs = v;
    v = cfg.idleSec; if (!number("ARCHIVE_IDLE_SEC", v, 10, 86400)) return false; cfg.idleSec = v;
    v = cfg.maxBytes / 1000000; if (!number("ARCHIVE_MAX_MB", v, 0, 100000000)) return false;
    cfg.maxBytes = v * 1000000;
    v = cfg.maxDays; if (!number("ARCHIVE_DAYS", v, 0, 36500)) return false; cfg.maxDays = v;
    return true;
}

static string modeName(NodeArchive::Mode m) {
    return m == NodeArchive::Mode::CONTINUOUS ? "continuous" : "transmission";
}

static string formatName(NodeArchive::Format f) {
    if (f == NodeArchive::Format::STEREO) return "stereo";
    if (f == NodeArchive::Format::RATE_8K) return "8k";
    return "native";
}

static string policyName(NodeArchive::Policy p) {
    if (p == NodeArchive::Policy::ON) return "on";
    if (p == NodeArchive::Policy::NEVER) return "never";
    return "off";
}

// ----- Starting and stopping -----------------------------------------------

bool NodeArchive::start(const Config& cfg, string& err) {
    if (_running)
        return true;
    _cfg = cfg;
    // Make the folder, and the ones above it
    string path;
    for (size_t i = 0; i <= _cfg.dir.size(); i++) {
        if (i == _cfg.dir.size() || _cfg.dir[i] == '/') {
            if (!path.empty() && mkdir(path.c_str(), 0755) != 0 && errno != EEXIST) {
                err = "can't make " + path + ": " + strerror(errno);
                return false;
            }
        }
        if (i < _cfg.dir.size())
            path += _cfg.dir[i];
    }
    if (access(_cfg.dir.c_str(), W_OK) != 0) {
        err = "can't write to " + _cfg.dir;
        return false;
    }
    while (_cfg.dir.size() > 1 && _cfg.dir.back() == '/')
        _cfg.dir.pop_back();

    if (_cfg.format == Format::STEREO)
        _mixer.addStereoSink([this](const int16_t* pcm, unsigned frames) {
            _mix.assign(pcm, pcm + frames * 2); _haveMix = true; });
    else
        _mixer.addMonoSink([this](const int16_t* pcm, unsigned frames) {
            _mix.assign(pcm, pcm + frames); _haveMix = true; });

    _enabled = _cfg.policy == Policy::ON;
    _running = true;
    _thread = thread([this]() { _run(); });
    _log.info("Archive %s: %s, %s, %s in %s (at most %llu MB, %u days)", _cfg.node.c_str(),
        _enabled ? "on" : (_cfg.policy == Policy::NEVER ? "never" : "off until turned on"),
        modeName(_cfg.mode).c_str(), formatName(_cfg.format).c_str(), _cfg.dir.c_str(),
        (unsigned long long)(_cfg.maxBytes / 1000000), _cfg.maxDays);
    return true;
}

void NodeArchive::stop() {
    if (!_running)
        return;
    // (the audio has stopped, so this thread can finish the file)
    if (_inFile)
        _close();
    {
        lock_guard<mutex> g(_mutex);
        _running = false;
    }
    _cond.notify_all();
    if (_thread.joinable())
        _thread.join();
}

bool NodeArchive::setEnabled(bool on, string& err) {
    if (on && _cfg.policy == Policy::NEVER) {
        err = "archiving is never allowed on this node (ARCHIVE=NEVER)";
        return false;
    }
    if (!_running) {
        err = "the archive isn't running";
        return false;
    }
    if (_enabled != on)
        _log.info("Archive %s: turned %s", _cfg.node.c_str(), on ? "on" : "off");
    _enabled = on;
    return true;
}

// ----- The audio thread -----------------------------------------------------

void NodeArchive::_post(Command&& c) {
    {
        lock_guard<mutex> g(_mutex);
        if (c.kind == Command::FRAME && _queue.size() >= MAX_QUEUE) {
            _dropped++;
            return;
        }
        _queue.push_back(std::move(c));
    }
    _cond.notify_one();
}

void NodeArchive::_open(const string& label) {
    Command c;
    c.kind = Command::OPEN;
    c.label = label;
    c.time = time(nullptr);
    c.channels = _channels();
    _post(std::move(c));
    _inFile = true;
    _fileRate = 0;
    _fileFrames = 0;
    _recording = true;
}

void NodeArchive::_frame(const int16_t* pcm) {
    Command c;
    c.kind = Command::FRAME;
    c.pcm.assign(pcm, pcm + FRAME * _channels());
    _post(std::move(c));
    _fileFrames++;
}

void NodeArchive::_flushHeld(unsigned maxFrames) {
    unsigned n = 0;
    for (const auto& f : _held) {
        if (n++ >= maxFrames)
            break;
        _frame(f.data());
    }
    _held.clear();
}

void NodeArchive::_close() {
    _flushHeld(TAIL_FRAMES);
    Command c;
    c.kind = Command::CLOSE;
    c.channels = _channels();
    c.rate = _cfg.format == Format::RATE_8K ? 8000 : (_fileRate ? _fileRate : 48000);
    _post(std::move(c));
    _inFile = false;
    _quietFrames = 0;
    _recording = false;
}

static string periodKey(bool hourly) {
    const time_t t = time(nullptr);
    struct tm tmv;
    localtime_r(&t, &tmv);
    char b[32];
    strftime(b, sizeof(b), hourly ? "%Y%m%d%H" : "%Y%m%d", &tmv);
    return b;
}

void NodeArchive::tapAudio(const BridgeTapSource* sources, unsigned count) {
    if (!_running)
        return;
    if (!_enabled) {
        if (_inFile)
            _close();
        _held.clear();
        return;
    }

    // Who is heard, and the highest rate among them
    bool heard = false;
    unsigned rate = 0;
    const char* first = nullptr;
    for (unsigned i = 0; i < count; i++) {
        const BridgeTapSource& s = sources[i];
        bool loud = false;
        for (const int16_t* p : { s.a, s.b }) {
            if (!p || loud)
                continue;
            double sum = 0;
            for (unsigned k = 0; k < FRAME; k += 4)
                sum += (double)p[k] * p[k];
            loud = sum / (FRAME / 4) > HEARD_MEAN_SQUARE;
        }
        if (loud || s.keyed) {
            heard = true;
            rate = std::max(rate, s.rate);
            if (!first)
                first = s.name ? s.name : "playback";
        }
    }

    // The mix (into _mix)
    _haveMix = false;
    _mixer.tapAudio(sources, count);
    if (!_haveMix)
        return;
    const int16_t* pcm = _mix.data();

    // A new day (or hour) ends a continuous file
    if (_cfg.mode == Mode::CONTINUOUS && (_tick++ % 50) == 0) {
        const string p = periodKey(_cfg.hourly);
        if (_inFile && p != _period)
            _close();
        _period = p;
    }

    if (heard) {
        if (!_inFile)
            _open(_cfg.mode == Mode::CONTINUOUS ? _cfg.node : string(first ? first : "unknown"));
        else if (!_held.empty())
            // The quiet before this: all of it inside a transmission, the tail
            // and the gap between transmissions in a continuous file
            _flushHeld(_cfg.mode == Mode::CONTINUOUS ? TAIL_FRAMES + _cfg.gapMs / 20 :
                (unsigned)_held.size());
        _fileRate = std::max(_fileRate, rate);
        _quietFrames = 0;
        _frame(pcm);
        // A long one is split
        if (_fileFrames >= _cfg.maxFileSec * 50) {
            _close();
            _open(_cfg.mode == Mode::CONTINUOUS ? _cfg.node : string(first ? first : "unknown"));
            _fileRate = rate;
        }
        return;
    }

    // Quiet
    if (!_inFile)
        return;
    _quietFrames++;
    // (only what could still be written is kept)
    const unsigned keep = _cfg.mode == Mode::CONTINUOUS ? TAIL_FRAMES + _cfg.gapMs / 20 :
        _cfg.hangMs / 20;
    if (_held.size() < keep)
        _held.emplace_back(pcm, pcm + FRAME * _channels());
    const unsigned endFrames = _cfg.mode == Mode::CONTINUOUS ? _cfg.idleSec * 50 :
        _cfg.hangMs / 20;
    if (_quietFrames >= endFrames)
        _close();
}

// ----- The writer thread ----------------------------------------------------

static void putWavHeader(FILE* f, unsigned rate, unsigned channels, uint32_t dataBytes) {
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
    put16(1);
    put16(channels);
    put32(rate);
    put32(rate * 2 * channels);
    put16(2 * channels);
    put16(16);
    fwrite("data", 1, 4, f);
    put32(dataBytes);
}

bool NodeArchive::wavInfo(const string& path, unsigned& rate, unsigned& channels,
    double& seconds) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f)
        return false;
    uint8_t h[44];
    const bool ok = fread(h, 1, 44, f) == 44 && memcmp(h, "RIFF", 4) == 0 &&
        memcmp(h + 8, "WAVE", 4) == 0;
    fclose(f);
    if (!ok)
        return false;
    channels = h[22] | (h[23] << 8);
    rate = h[24] | (h[25] << 8) | (h[26] << 16) | ((uint32_t)h[27] << 24);
    const uint32_t data = h[40] | (h[41] << 8) | (h[42] << 16) | ((uint32_t)h[43] << 24);
    seconds = (rate && channels) ? (double)data / (rate * 2.0 * channels) : 0;
    return true;
}

bool NodeArchive::goodName(const string& name) {
    if (name.empty() || name.size() > 200 || name[0] == '.')
        return false;
    if (name.size() < 5 || name.compare(name.size() - 4, 4, ".wav") != 0)
        return false;
    for (char c : name)
        if (!(isalnum((unsigned char)c) || c == '-' || c == '_' || c == '.'))
            return false;
    return name.find("..") == string::npos;
}

void NodeArchive::_run() {
    _recover();
    _retention();
    auto lastRetention = chrono::steady_clock::now();
    while (true) {
        Command c;
        {
            unique_lock<mutex> lk(_mutex);
            _cond.wait_for(lk, chrono::seconds(60), [this]() { return !_queue.empty() || !_running; });
            if (_queue.empty()) {
                if (!_running)
                    break;
            } else {
                c = std::move(_queue.front());
                _queue.pop_front();
            }
            if (_dropped) {
                _log.error("Archive %s: the disk is too slow, %u frames lost", _cfg.node.c_str(), _dropped);
                _dropped = 0;
            }
        }
        if (c.kind == Command::OPEN || c.kind == Command::CLOSE || !c.pcm.empty())
            _handle(c);
        if (chrono::steady_clock::now() - lastRetention > chrono::hours(1)) {
            _retention();
            lastRetention = chrono::steady_clock::now();
        }
    }
    // A file that wasn't closed (stopped in the middle)
    if (_part) {
        fclose(_part);
        _part = nullptr;
        _finish(_partPath, _finalPath, _partChannels, 48000);
    }
}

void NodeArchive::_handle(Command& c) {
    if (c.kind == Command::OPEN) {
        if (_part) {
            fclose(_part);
            _part = nullptr;
            _finish(_partPath, _finalPath, _partChannels, 48000);
        }
        // The name, not used already (by a finished file or one being made)
        const string base = WavArchive::fileName(c.time, c.label);
        string name = base;
        for (unsigned n = 2; n < 1000; n++) {
            struct stat st;
            const string part = _cfg.dir + "/." + name + ".c1.part";
            const string part2 = _cfg.dir + "/." + name + ".c2.part";
            if (stat((_cfg.dir + "/" + name).c_str(), &st) != 0 && stat(part.c_str(), &st) != 0 &&
                stat(part2.c_str(), &st) != 0)
                break;
            name = base.substr(0, base.size() - 4) + "-" + to_string(n) + ".wav";
        }
        _finalPath = _cfg.dir + "/" + name;
        _partChannels = c.channels;
        _partPath = _cfg.dir + "/." + name + ".c" + to_string(c.channels) + ".part";
        _part = fopen(_partPath.c_str(), "wb");
        if (!_part)
            _log.error("Archive %s: can't make %s: %s", _cfg.node.c_str(), _partPath.c_str(),
                strerror(errno));
    }
    else if (c.kind == Command::FRAME) {
        if (!_part)
            return;
        vector<uint8_t> b(c.pcm.size() * 2);
        for (size_t i = 0; i < c.pcm.size(); i++) {
            b[2 * i] = (uint8_t)(c.pcm[i] & 0xff);
            b[2 * i + 1] = (uint8_t)((c.pcm[i] >> 8) & 0xff);
        }
        if (fwrite(b.data(), 1, b.size(), _part) != b.size()) {
            _log.error("Archive %s: can't write %s: %s", _cfg.node.c_str(), _partPath.c_str(),
                strerror(errno));
            fclose(_part);
            _part = nullptr;
            unlink(_partPath.c_str());
        }
    }
    else {
        if (!_part)
            return;
        fclose(_part);
        _part = nullptr;
        _finish(_partPath, _finalPath, c.channels, c.rate);
        _retention();
    }
}

// The 48 kHz audio in the .part file, at the rate wanted, as the WAV file
void NodeArchive::_finish(const string& part, const string& final, unsigned channels,
    unsigned rate) {
    FILE* in = fopen(part.c_str(), "rb");
    if (!in) {
        _log.error("Archive %s: can't read %s", _cfg.node.c_str(), part.c_str());
        return;
    }
    if (rate != 8000 && rate != 16000)
        rate = 48000;
    // Made under a hidden name, and named when it is whole
    const string tmp = part + ".wav";
    FILE* out = fopen(tmp.c_str(), "wb");
    if (!out) {
        _log.error("Archive %s: can't make %s: %s", _cfg.node.c_str(), tmp.c_str(), strerror(errno));
        fclose(in);
        return;
    }
    putWavHeader(out, rate, channels, 0);
    Resampler rs[2];
    for (unsigned ch = 0; ch < channels; ch++)
        rs[ch].setRates(48000, rate);
    const unsigned outFrame = FRAME * rate / 48000;
    vector<uint8_t> raw(FRAME * channels * 2);
    vector<int16_t> chIn(FRAME), chOut(outFrame);
    vector<int16_t> outPcm(outFrame * channels);
    vector<uint8_t> outRaw(outFrame * channels * 2);
    uint32_t dataBytes = 0;
    bool ok = true;
    while (fread(raw.data(), 1, raw.size(), in) == raw.size()) {
        for (unsigned ch = 0; ch < channels; ch++) {
            for (unsigned k = 0; k < FRAME; k++) {
                const size_t ix = 2 * (k * channels + ch);
                chIn[k] = (int16_t)(raw[ix] | (raw[ix + 1] << 8));
            }
            rs[ch].resample(chIn.data(), FRAME, chOut.data(), outFrame);
            for (unsigned k = 0; k < outFrame; k++)
                outPcm[k * channels + ch] = chOut[k];
        }
        for (size_t i = 0; i < outPcm.size(); i++) {
            outRaw[2 * i] = (uint8_t)(outPcm[i] & 0xff);
            outRaw[2 * i + 1] = (uint8_t)((outPcm[i] >> 8) & 0xff);
        }
        if (fwrite(outRaw.data(), 1, outRaw.size(), out) != outRaw.size()) {
            ok = false;
            break;
        }
        dataBytes += outRaw.size();
    }
    fclose(in);
    fseek(out, 0, SEEK_SET);
    putWavHeader(out, rate, channels, dataBytes);
    if (fclose(out) != 0)
        ok = false;
    if (!ok) {
        _log.error("Archive %s: can't write %s (disk full?)", _cfg.node.c_str(), final.c_str());
        unlink(tmp.c_str());
        return;
    }
    if (rename(tmp.c_str(), final.c_str()) != 0) {
        _log.error("Archive %s: can't name %s: %s", _cfg.node.c_str(), final.c_str(), strerror(errno));
        unlink(tmp.c_str());
        return;
    }
    unlink(part.c_str());
    const double sec = (double)dataBytes / (rate * 2.0 * channels);
    _log.info("Archive %s: %s (%.1f s, %u Hz, %s)", _cfg.node.c_str(),
        final.substr(final.rfind('/') + 1).c_str(), sec, rate, channels == 2 ? "stereo" : "mono");
}

// Files that were being made when the program stopped (48 kHz, since the
// callers' rates aren't known any more)
void NodeArchive::_recover() {
    DIR* d = opendir(_cfg.dir.c_str());
    if (!d)
        return;
    vector<string> parts;
    while (struct dirent* e = readdir(d)) {
        const string n = e->d_name;
        if (n.size() > 6 && n[0] == '.' && n.compare(n.size() - 5, 5, ".part") == 0)
            parts.push_back(n);
        // (a file that was being named when it stopped)
        else if (n.size() > 9 && n[0] == '.' && n.compare(n.size() - 9, 9, ".part.wav") == 0)
            unlink((_cfg.dir + "/" + n).c_str());
    }
    closedir(d);
    for (const string& n : parts) {
        // .<name>.wav.c<channels>.part
        const size_t c = n.rfind(".c");
        if (c == string::npos || c < 2)
            continue;
        const unsigned channels = n[c + 2] == '2' ? 2 : 1;
        string name = n.substr(1, c - 1);
        struct stat st;
        if (stat((_cfg.dir + "/" + name).c_str(), &st) == 0)
            name = name.substr(0, name.size() - 4) + "-recovered.wav";
        _log.info("Archive %s: finishing %s (the program stopped while it was made)",
            _cfg.node.c_str(), name.c_str());
        _finish(_cfg.dir + "/" + n, _cfg.dir + "/" + name, channels, 48000);
    }
}

vector<NodeArchive::FileInfo> NodeArchive::list(unsigned max) const {
    vector<FileInfo> files;
    DIR* d = opendir(_cfg.dir.c_str());
    if (!d)
        return files;
    while (struct dirent* e = readdir(d)) {
        const string n = e->d_name;
        if (!goodName(n))
            continue;
        struct stat st;
        if (stat((_cfg.dir + "/" + n).c_str(), &st) != 0 || !S_ISREG(st.st_mode))
            continue;
        FileInfo fi;
        fi.name = n;
        fi.bytes = st.st_size;
        fi.mtime = st.st_mtime;
        files.push_back(fi);
    }
    closedir(d);
    // Newest first (the names start with the time)
    sort(files.begin(), files.end(), [](const FileInfo& a, const FileInfo& b) {
        return a.mtime != b.mtime ? a.mtime > b.mtime : a.name > b.name; });
    if (max && files.size() > max)
        files.resize(max);
    for (FileInfo& fi : files)
        wavInfo(_cfg.dir + "/" + fi.name, fi.rate, fi.channels, fi.seconds);
    return files;
}

void NodeArchive::_updateTotals() {
    DIR* d = opendir(_cfg.dir.c_str());
    uint64_t bytes = 0;
    unsigned n = 0;
    if (d) {
        while (struct dirent* e = readdir(d)) {
            if (!goodName(e->d_name))
                continue;
            struct stat st;
            if (stat((_cfg.dir + "/" + e->d_name).c_str(), &st) == 0 && S_ISREG(st.st_mode)) {
                bytes += st.st_size;
                n++;
            }
        }
        closedir(d);
    }
    _files = n;
    _bytes = bytes;
}

void NodeArchive::_retention() {
    vector<FileInfo> files;
    DIR* d = opendir(_cfg.dir.c_str());
    if (d) {
        while (struct dirent* e = readdir(d)) {
            if (!goodName(e->d_name))
                continue;
            struct stat st;
            if (stat((_cfg.dir + "/" + e->d_name).c_str(), &st) == 0 && S_ISREG(st.st_mode)) {
                FileInfo fi;
                fi.name = e->d_name;
                fi.bytes = st.st_size;
                fi.mtime = st.st_mtime;
                files.push_back(fi);
            }
        }
        closedir(d);
    }
    // Oldest first
    sort(files.begin(), files.end(), [](const FileInfo& a, const FileInfo& b) {
        return a.mtime != b.mtime ? a.mtime < b.mtime : a.name < b.name; });
    uint64_t total = 0;
    for (const FileInfo& f : files)
        total += f.bytes;
    const time_t now = time(nullptr);
    unsigned removed = 0;
    for (const FileInfo& f : files) {
        const bool tooOld = _cfg.maxDays > 0 && now - f.mtime > (time_t)_cfg.maxDays * 86400;
        const bool tooBig = _cfg.maxBytes > 0 && total > _cfg.maxBytes;
        if (!tooOld && !tooBig)
            break;
        if (unlink((_cfg.dir + "/" + f.name).c_str()) == 0) {
            total -= f.bytes;
            removed++;
            _log.info("Archive %s: %s deleted (%s)", _cfg.node.c_str(), f.name.c_str(),
                tooOld ? "older than the limit" : "over the size limit");
        }
    }
    _updateTotals();
}

bool NodeArchive::remove(const string& name, string& err) {
    if (!goodName(name)) {
        err = "no file called " + name;
        return false;
    }
    if (unlink((_cfg.dir + "/" + name).c_str()) != 0) {
        err = name + ": " + strerror(errno);
        return false;
    }
    _log.info("Archive %s: %s deleted", _cfg.node.c_str(), name.c_str());
    _updateTotals();
    return true;
}

bool NodeArchive::read(const string& name, uint64_t offset, size_t len, string& data,
    uint64_t& size, string& err) const {
    if (!goodName(name)) {
        err = "no file called " + name;
        return false;
    }
    if (_cfg.policy == Policy::NEVER) {
        err = "archiving is never allowed on this node";
        return false;
    }
    const string path = _cfg.dir + "/" + name;
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) {
        err = "no file called " + name;
        return false;
    }
    struct stat st;
    if (fstat(fileno(f), &st) != 0) {
        fclose(f);
        err = "can't read " + name;
        return false;
    }
    size = st.st_size;
    data.clear();
    if (offset < size) {
        len = (size_t)std::min<uint64_t>(len, size - offset);
        data.resize(len);
        fseeko(f, (off_t)offset, SEEK_SET);
        data.resize(fread(&data[0], 1, len, f));
    }
    fclose(f);
    return true;
}

// ----- Commands ---------------------------------------------------------------

string NodeArchive::statusJson() const {
    json j;
    j["state"] = _cfg.policy == Policy::NEVER ? "never" : (_enabled ? "on" : "off");
    j["recording"] = (bool)_recording;
    j["files"] = (unsigned)_files;
    j["bytes"] = (uint64_t)_bytes;
    return j.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
}

string NodeArchive::command(const vector<string>& words, bool canChange) {
    // (the words after "archive")
    const string verb = words.size() > 0 ? words[0] : "";
    char b[256];
    if (verb.empty() || verb == "status") {
        string s = "Archive: ";
        s += _cfg.policy == Policy::NEVER ? "never (ARCHIVE=NEVER)" :
            (_enabled ? (_recording ? "on, recording now" : "on") : "off");
        s += "\nMode: ";
        if (_cfg.mode == Mode::TRANSMISSION) {
            snprintf(b, sizeof(b), "a file for each transmission (it ends after %u ms of quiet)",
                _cfg.hangMs);
            s += b;
        } else {
            snprintf(b, sizeof(b), "continuous, without the quiet (%u ms kept between "
                "transmissions), a file each %s or after %u s of quiet", _cfg.gapMs,
                _cfg.hourly ? "hour" : "day", _cfg.idleSec);
            s += b;
        }
        s += "\nFormat: ";
        s += _cfg.format == Format::RATE_8K ? "8 kHz 16-bit mono" :
            (_cfg.format == Format::STEREO ? "the callers' highest rate, stereo" :
            "the callers' highest rate, mono");
        snprintf(b, sizeof(b), "\nFolder: %s\nFiles: %u, %.1f MB (limits: %llu MB, %u days)\n",
            _cfg.dir.c_str(), (unsigned)_files, _bytes / 1e6,
            (unsigned long long)(_cfg.maxBytes / 1000000), _cfg.maxDays);
        s += b;
        return s;
    }
    if (verb == "on" || verb == "off") {
        if (!canChange)
            return "Not allowed here.\n";
        string err;
        if (!setEnabled(verb == "on", err))
            return err + "\n";
        return string("Archive ") + (verb == "on" ? "on" : "off") + ".\n";
    }
    if (verb == "list" || verb == "json") {
        unsigned max = 50;
        if (words.size() > 1)
            max = (unsigned)std::max(1, atoi(words[1].c_str()));
        const vector<FileInfo> files = list(max);
        if (verb == "json") {
            json j = json::parse(statusJson());
            j["mode"] = modeName(_cfg.mode);
            j["format"] = formatName(_cfg.format);
            j["policy"] = policyName(_cfg.policy);
            j["list"] = json::array();
            for (const FileInfo& f : files)
                j["list"].push_back({ { "name", f.name }, { "bytes", f.bytes },
                    { "time", (long long)f.mtime }, { "seconds", std::round(f.seconds * 10) / 10 },
                    { "rate", f.rate }, { "channels", f.channels } });
            return j.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace) + "\n";
        }
        if (files.empty())
            return "No files.\n";
        string s;
        for (const FileInfo& f : files) {
            struct tm tmv;
            localtime_r(&f.mtime, &tmv);
            char t[32];
            strftime(t, sizeof(t), "%Y-%m-%d %H:%M:%S", &tmv);
            snprintf(b, sizeof(b), "%-48s %10llu  %s  %7.1f s  %u Hz %s\n", f.name.c_str(),
                (unsigned long long)f.bytes, t, f.seconds, f.rate, f.channels == 2 ? "stereo" : "mono");
            s += b;
        }
        return s;
    }
    if (verb == "delete") {
        if (!canChange)
            return "Not allowed here.\n";
        if (words.size() < 2)
            return "Usage: archive delete <file>\n";
        string err;
        if (!remove(words[1], err))
            return err + "\n";
        return words[1] + " deleted.\n";
    }
    return "Usage: archive [on|off|list [n]|json [n]|delete <file>]\n";
}

    }
}
