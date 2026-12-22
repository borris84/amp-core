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
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <system_error>

#include "SpeechCache.h"

using namespace std;
namespace fs = std::filesystem;

namespace kc1fsz {
    namespace amp {

static const char MAGIC[] = "AMPSPEECH1\n";
static const size_t MAGIC_LEN = sizeof(MAGIC) - 1;
static const char* SUFFIX = ".pcm";

string SpeechCache::fileName(const string& key) {
    // FNV-1a, 64 bits
    uint64_t h = 0xcbf29ce484222325ULL;
    for (unsigned char c : key) {
        h ^= c;
        h *= 0x100000001b3ULL;
    }
    char buf[32];
    snprintf(buf, sizeof(buf), "%016llx", (unsigned long long)h);
    return string(buf) + SUFFIX;
}

bool SpeechCache::open(const string& dir, uint64_t maxBytes, string& err) {
    _dir.clear();
    _bytes = 0;
    _count = 0;
    error_code ec;
    fs::create_directories(dir, ec);
    if (!fs::is_directory(dir, ec)) {
        err = "can't make the folder " + dir + (ec ? ": " + ec.message() : "");
        return false;
    }
    // (that it can be written to)
    const fs::path probe = fs::path(dir) / ".probe";
    {
        ofstream f(probe, ios::binary);
        if (!f.is_open()) {
            err = "can't write to " + dir;
            return false;
        }
    }
    fs::remove(probe, ec);
    for (const auto& e : fs::directory_iterator(dir, ec)) {
        if (!e.is_regular_file(ec))
            continue;
        const string name = e.path().filename().string();
        // (a file that was being written when the program stopped)
        if (name.ends_with(".tmp")) {
            fs::remove(e.path(), ec);
            continue;
        }
        if (!name.ends_with(SUFFIX))
            continue;
        _bytes += e.file_size(ec);
        _count++;
    }
    _dir = dir;
    _maxBytes = maxBytes;
    _makeRoom();
    return true;
}

bool SpeechCache::get(const string& key, vector<int16_t>& pcm) {
    if (_dir.empty())
        return false;
    const fs::path p = fs::path(_dir) / fileName(key);
    ifstream f(p, ios::binary);
    if (!f.is_open())
        return false;
    char magic[MAGIC_LEN];
    uint8_t lenBytes[4];
    if (!f.read(magic, MAGIC_LEN) || string(magic, MAGIC_LEN) != MAGIC ||
        !f.read((char*)lenBytes, 4))
        return false;
    const uint32_t keyLen = lenBytes[0] | (lenBytes[1] << 8) | (lenBytes[2] << 16) | 
        ((uint32_t)lenBytes[3] << 24);
    if (keyLen != key.size())
        return false;
    string stored(keyLen, '\0');
    if (!f.read(stored.data(), keyLen) || stored != key)
        return false;
    string data((istreambuf_iterator<char>(f)), istreambuf_iterator<char>());
    const size_t n = data.size() / 2;
    if (n == 0)
        return false;
    pcm.resize(n);
    for (size_t i = 0; i < n; i++)
        pcm[i] = (int16_t)((uint8_t)data[2 * i] | ((uint8_t)data[2 * i + 1] << 8));
    f.close();
    // Just used: the last to go
    error_code ec;
    fs::last_write_time(p, fs::file_time_type::clock::now(), ec);
    return true;
}

bool SpeechCache::put(const string& key, const vector<int16_t>& pcm, string& err) {
    if (_dir.empty() || pcm.empty())
        return false;
    const fs::path p = fs::path(_dir) / fileName(key);
    const fs::path tmp = fs::path(_dir) / (fileName(key) + ".tmp");
    string out;
    out.reserve(MAGIC_LEN + 4 + key.size() + 2 * pcm.size());
    out.append(MAGIC, MAGIC_LEN);
    const uint32_t keyLen = key.size();
    for (int i = 0; i < 4; i++)
        out += (char)((keyLen >> (8 * i)) & 0xff);
    out += key;
    for (int16_t s : pcm) {
        out += (char)(s & 0xff);
        out += (char)((s >> 8) & 0xff);
    }
    {
        ofstream f(tmp, ios::binary | ios::trunc);
        if (!f.is_open() || !f.write(out.data(), out.size())) {
            err = "can't write " + tmp.string();
            error_code ec;
            fs::remove(tmp, ec);
            return false;
        }
    }
    error_code ec;
    // (a file of the same name is replaced: another key with the same hash)
    uint64_t was = 0;
    const bool existed = fs::exists(p, ec);
    if (existed)
        was = fs::file_size(p, ec);
    // Written whole, then put in place: a reader never sees half of it
    fs::rename(tmp, p, ec);
    if (ec) {
        err = "can't rename " + tmp.string() + ": " + ec.message();
        fs::remove(tmp, ec);
        return false;
    }
    if (existed) {
        _bytes -= min(_bytes, was);
        _count--;
    }
    _bytes += out.size();
    _count++;
    _makeRoom();
    return true;
}

void SpeechCache::_makeRoom() {
    if (_bytes <= _maxBytes)
        return;
    struct F { fs::path p; fs::file_time_type t; uint64_t size; };
    vector<F> files;
    error_code ec;
    for (const auto& e : fs::directory_iterator(_dir, ec)) {
        if (!e.is_regular_file(ec) || !e.path().filename().string().ends_with(SUFFIX))
            continue;
        files.push_back({ e.path(), e.last_write_time(ec), e.file_size(ec) });
    }
    sort(files.begin(), files.end(), [](const F& a, const F& b) { return a.t < b.t; });
    const uint64_t goal = _maxBytes / 10 * 9;
    _bytes = 0;
    for (const F& f : files)
        _bytes += f.size;
    _count = files.size();
    for (const F& f : files) {
        if (_bytes <= goal)
            break;
        if (fs::remove(f.p, ec)) {
            _bytes -= min(_bytes, f.size);
            _count--;
        }
    }
}

    }
}
