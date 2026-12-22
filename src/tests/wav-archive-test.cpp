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
 *
 * Tests for the WAV files of the archive of what callers send to the parrot.
 */
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <regex>
#include <string>
#include <vector>

#include "kc1fsz-tools/linux/MTLog.h"

#include "WavArchive.h"

using namespace std;
using namespace kc1fsz;
using namespace kc1fsz::amp;

#define CHECK(cond) do { if (!(cond)) { \
    cout << "FAILED line " << __LINE__ << ": " #cond << endl; exit(1); } } while (0)

static vector<string> list(const string& dir) {
    vector<string> r;
    DIR* d = opendir(dir.c_str());
    while (struct dirent* e = readdir(d))
        if (e->d_name[0] != '.')
            r.push_back(e->d_name);
    closedir(d);
    sort(r.begin(), r.end());
    return r;
}

struct Wav {
    bool ok = false;
    unsigned rate = 0, channels = 0, bits = 0;
    uint32_t dataBytes = 0, riffBytes = 0, byteRate = 0;
    vector<int16_t> samples;
};

static Wav readWav(const string& path) {
    Wav w;
    ifstream f(path, ios::binary);
    vector<uint8_t> d((istreambuf_iterator<char>(f)), istreambuf_iterator<char>());
    if (d.size() < 44 || memcmp(d.data(), "RIFF", 4) != 0 || memcmp(d.data() + 8, "WAVEfmt ", 8) != 0 ||
        memcmp(d.data() + 36, "data", 4) != 0)
        return w;
    auto u32 = [&](size_t o) { return (uint32_t)d[o] | (d[o + 1] << 8) | (d[o + 2] << 16) | ((uint32_t)d[o + 3] << 24); };
    auto u16 = [&](size_t o) { return (unsigned)(d[o] | (d[o + 1] << 8)); };
    w.riffBytes = u32(4);
    CHECK(u16(20) == 1);
    w.channels = u16(22);
    w.rate = u32(24);
    w.byteRate = u32(28);
    w.bits = u16(34);
    w.dataBytes = u32(40);
    for (size_t i = 44; i + 1 < d.size(); i += 2)
        w.samples.push_back((int16_t)(d[i] | (d[i + 1] << 8)));
    w.ok = true;
    return w;
}

int main(int, const char**) {

    // File names: local time, a dash, the node or call sign
    {
        struct tm t = { 0 };
        t.tm_year = 2026 - 1900; t.tm_mon = 11; t.tm_mday = 2; t.tm_hour = 7; t.tm_min = 5; t.tm_sec = 9;
        t.tm_isdst = -1;
        const time_t tt = mktime(&t);
        CHECK(WavArchive::fileName(tt, "61057") == "2026-12-02-07-05-09-61057.wav");
        CHECK(WavArchive::fileName(tt, "KC1FSZ") == "2026-12-02-07-05-09-KC1FSZ.wav");
        // Nothing that can't be in a file name (or move it out of the folder)
        CHECK(WavArchive::fileName(tt, "W1AW/P") == "2026-12-02-07-05-09-W1AW_P.wav");
        CHECK(WavArchive::fileName(tt, "../../etc") == "2026-12-02-07-05-09-______etc.wav");
        CHECK(WavArchive::fileName(tt, "") == "2026-12-02-07-05-09-unknown.wav");
        CHECK(WavArchive::fileName(tt, "K1-ABC_2") == "2026-12-02-07-05-09-K1-ABC_2.wav");
    }

    MTLog log;
    const string dir = "/tmp/amp-wav-archive-test/a/b";
    if (system("rm -rf /tmp/amp-wav-archive-test") != 0) { }

    // Files at each of the sampling rates, with the audio that was written
    {
        WavArchive a(log);
        string err;
        CHECK(a.start(dir, err));   // (the folders are made)
        struct stat st;
        CHECK(stat(dir.c_str(), &st) == 0 && S_ISDIR(st.st_mode));

        const unsigned rates[] = { 8000, 16000, 48000 };
        const char* labels[] = { "1001", "W1AW/P", "61057" };
        for (int i = 0; i < 3; i++) {
            const uint32_t id = a.open(labels[i], rates[i]);
            CHECK(id != 0);
            // One second in 20 ms blocks: a ramp so that every sample is different
            const unsigned block = rates[i] / 50;
            int16_t v = 0;
            for (int b = 0; b < 50; b++) {
                vector<int16_t> pcm(block);
                for (auto& s : pcm)
                    s = v++;
                a.write(id, pcm.data(), pcm.size());
            }
            a.close(id);
        }
        a.stop();

        auto names = list(dir);
        CHECK(names.size() == 3);
        regex re("^\\d{4}-\\d\\d-\\d\\d-\\d\\d-\\d\\d-\\d\\d-(1001|W1AW_P|61057)\\.wav$");
        for (const auto& n : names) {
            CHECK(regex_match(n, re));
            Wav w = readWav(dir + "/" + n);
            CHECK(w.ok);
            const unsigned rate = n.find("-1001.") != string::npos ? 8000 : 
                n.find("-W1AW_P.") != string::npos ? 16000 : 48000;
            cout << n << ": " << w.rate << " Hz, " << w.samples.size() << " samples" << endl;
            CHECK(w.rate == rate && w.channels == 1 && w.bits == 16);
            CHECK(w.byteRate == rate * 2);
            CHECK(w.samples.size() == rate && w.dataBytes == rate * 2 && w.riffBytes == 36 + rate * 2);
            for (unsigned i = 0; i < w.samples.size(); i++)
                CHECK(w.samples[i] == (int16_t)i);
        }
    }

    // The same node twice in a second gets a different name
    {
        WavArchive a(log);
        string err;
        CHECK(a.start(dir, err));
        const int16_t pcm[160] = { 5 };
        // (the time of each is the time it is opened: they land in one second often 
        // but not always, so make a lot)
        for (int i = 0; i < 6; i++) {
            const uint32_t id = a.open("7777", 8000);
            a.write(id, pcm, 160);
            a.close(id);
        }
        a.stop();
        unsigned count = 0;
        for (const auto& n : list(dir))
            if (n.find("-7777") != string::npos) count++;
        CHECK(count == 6);
    }

    // Closing is done when stopping, and a header is right while the file is still open
    {
        WavArchive a(log);
        string err;
        CHECK(a.start(dir, err));
        const uint32_t id = a.open("4242", 16000);
        vector<int16_t> pcm(320, 1000);
        for (int i = 0; i < 100; i++)
            a.write(id, pcm.data(), pcm.size());
        // (not closed: stop() finishes it)
        a.stop();
        for (const auto& n : list(dir)) {
            if (n.find("-4242") == string::npos)
                continue;
            Wav w = readWav(dir + "/" + n);
            CHECK(w.ok && w.samples.size() == 32000 && w.dataBytes == 64000);
        }
    }

    // Problems
    {
        WavArchive a(log);
        string err;
        CHECK(!a.start("", err));
        CHECK(!a.start("/proc/nope/archive", err));
        cout << "expected: " << err << endl;
        // Nothing happens if it isn't running
        CHECK(a.open("1", 8000) == 0);
        a.write(0, nullptr, 0);
        a.close(0);
    }

    if (system("rm -rf /tmp/amp-wav-archive-test") != 0) { }
    cout << "All archive tests passed" << endl;
    return 0;
}
