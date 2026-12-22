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
 * NodeArchive: transmissions and continuous files, the rate of a file, 8 kHz,
 * stereo places, turning it on and off, splitting, retention, recovery,
 * reading for downloads and the commands. The audio is handed over as the
 * Bridge would (20 ms at a time), only faster.
 */
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utime.h>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#include "kc1fsz-tools/linux/MTLog.h"

#include "amp/Ampersand.h"
#include "NodeArchive.h"

using namespace std;
using namespace kc1fsz;
using namespace kc1fsz::amp;

static int failures = 0;
#define CHECK(c) do { if (!(c)) { cout << "FAIL line " << __LINE__ << ": " #c << endl; failures++; } } while (0)

static const string ADIR = "/tmp/node-archive-test";
static const unsigned N = BLOCK_SIZE_48K;

struct Talker {
    string name;
    unsigned rate;
    double hz;
    vector<int16_t> pcm = vector<int16_t>(N);
    uint64_t ix = 0;
    void next(bool on) {
        for (unsigned i = 0; i < N; i++, ix++)
            pcm[i] = on ? (int16_t)(0.3 * 32767 * sin(2 * M_PI * hz * ix / 48000.0)) : 0;
    }
};

// frames of 20 ms: who talks (by index into talkers) for how many frames
static void feed(NodeArchive& a, vector<Talker>& talkers, const vector<pair<int, unsigned>>& script) {
    for (const auto& step : script) {
        for (unsigned f = 0; f < step.second; f++) {
            BridgeTapSource src[8];
            for (unsigned i = 0; i < talkers.size(); i++) {
                const bool on = step.first == (int)i || step.first == 99;
                talkers[i].next(on);
                src[i].id = i;
                src[i].a = talkers[i].pcm.data();
                src[i].b = nullptr;
                src[i].name = talkers[i].name.c_str();
                src[i].rate = talkers[i].rate;
                src[i].keyed = false;
            }
            a.tapAudio(src, talkers.size());
        }
    }
}

static void clean() {
    DIR* d = opendir(ADIR.c_str());
    if (d) {
        while (struct dirent* e = readdir(d))
            if (strcmp(e->d_name, ".") && strcmp(e->d_name, ".."))
                unlink((ADIR + "/" + e->d_name).c_str());
        closedir(d);
    }
    mkdir(ADIR.c_str(), 0755);
}

// The RMS (dBFS) of each channel of a WAV file
static void channelDb(const string& path, double& left, double& right) {
    ifstream f(path, ios::binary);
    vector<char> b((istreambuf_iterator<char>(f)), istreambuf_iterator<char>());
    const unsigned ch = (unsigned char)b[22];
    double s[2] = { 0, 0 };
    size_t n = 0;
    for (size_t i = 44; i + 2 * ch <= b.size(); i += 2 * ch, n++)
        for (unsigned c = 0; c < ch; c++) {
            const int16_t v = (int16_t)((unsigned char)b[i + 2 * c] | ((unsigned char)b[i + 2 * c + 1] << 8));
            s[c] += (double)v * v;
        }
    auto db = [&](double x) { return 10 * log10(x / max<size_t>(n, 1) / (32767.0 * 32767.0) + 1e-12); };
    left = db(s[0]);
    right = ch > 1 ? db(s[1]) : left;
}

static NodeArchive::Config config() {
    NodeArchive::Config c;
    c.node = "1999";
    c.dir = ADIR;
    c.policy = NodeArchive::Policy::ON;
    return c;
}

int main(int, const char**) {
    MTLog log;
    vector<Talker> two = { { "2001", 8000, 1000 }, { "2002", 16000, 1500 } };

    // Transmissions: one file each, at the rate of who was heard; 300 ms of the
    // quiet after each is kept
    {
        clean();
        NodeArchive a(log);
        string err;
        CHECK(a.start(config(), err));
        CHECK(a.isEnabled());
        feed(a, two, { { 0, 100 }, { -1, 150 }, { 1, 50 }, { -1, 150 }, { 99, 50 }, { -1, 150 } });
        CHECK(!a.isRecording());
        a.stop();
        auto files = a.list();
        CHECK(files.size() == 3);
        // (made in the same second: told apart by what is in them)
        int first = -1, second = -1, both = -1;
        for (unsigned i = 0; i < files.size(); i++) {
            cout << files[i].name << " " << files[i].seconds << " s " << files[i].rate << " Hz" << endl;
            if (fabs(files[i].seconds - 2.3) < 0.05) first = i;
            else if (files[i].name.find("-2002") != string::npos) second = i;
            else both = i;
        }
        CHECK(first >= 0 && second >= 0 && both >= 0);
        if (first >= 0 && second >= 0 && both >= 0) {
            CHECK(files[first].name.find("-2001") != string::npos);
            CHECK(files[first].rate == 8000 && files[first].channels == 1);
            CHECK(files[second].rate == 16000);
            CHECK(fabs(files[second].seconds - 1.3) < 0.05);
            // Both at once: the higher rate
            CHECK(files[both].rate == 16000 && files[both].name.find("-2001") != string::npos);
            double l, r;
            channelDb(ADIR + "/" + files[first].name, l, r);
            cout << "  level " << l << " dBFS" << endl;
            CHECK(l > -20 && l < -10);
        }
    }

    // 8 kHz, whoever is heard
    {
        clean();
        NodeArchive a(log);
        auto c = config();
        c.format = NodeArchive::Format::RATE_8K;
        string err;
        CHECK(a.start(c, err));
        feed(a, two, { { 1, 50 }, { -1, 150 } });
        a.stop();
        auto files = a.list();
        CHECK(files.size() == 1 && files[0].rate == 8000);
    }

    // Continuous: one file, the quiet between left out (and kept, with gapMs)
    for (unsigned gap : { 0u, 500u }) {
        clean();
        NodeArchive a(log);
        auto c = config();
        c.mode = NodeArchive::Mode::CONTINUOUS;
        c.gapMs = gap;
        string err;
        CHECK(a.start(c, err));
        feed(a, two, { { 0, 50 }, { -1, 200 }, { 0, 50 }, { -1, 200 } });
        CHECK(a.isRecording());
        a.stop();
        auto files = a.list();
        CHECK(files.size() == 1);
        if (files.size() == 1) {
            const double want = (50 + 15 + gap / 20 + 50 + 15) * 0.02;
            cout << "continuous, gap " << gap << ": " << files[0].name << " " << files[0].seconds
                 << " s (want " << want << ")" << endl;
            CHECK(fabs(files[0].seconds - want) < 0.05);
            CHECK(files[0].name.find("-1999") != string::npos);
            CHECK(files[0].rate == 8000);
        }
    }

    // Continuous: a file ends after idleSec of quiet
    {
        clean();
        NodeArchive a(log);
        auto c = config();
        c.mode = NodeArchive::Mode::CONTINUOUS;
        c.idleSec = 10;
        string err;
        CHECK(a.start(c, err));
        feed(a, two, { { 0, 50 }, { -1, 600 } });
        CHECK(!a.isRecording());
        feed(a, two, { { 0, 50 } });
        a.stop();
        CHECK(a.list().size() == 2);
    }

    // Stereo: each caller in its place
    {
        clean();
        NodeArchive a(log);
        auto c = config();
        c.format = NodeArchive::Format::STEREO;
        string err;
        CHECK(a.start(c, err));
        a.setPositions({ { "2001", -1.0f }, { "2002", 1.0f } });
        feed(a, two, { { 0, 50 }, { -1, 150 }, { 1, 50 }, { -1, 150 } });
        a.stop();
        auto files = a.list();
        CHECK(files.size() == 2);
        for (auto& f : files) {
            double l, r;
            channelDb(ADIR + "/" + f.name, l, r);
            cout << "stereo " << f.name << ": L " << l << " R " << r << " (" << f.channels << " ch, "
                 << f.rate << " Hz)" << endl;
            CHECK(f.channels == 2);
            if (f.name.find("-2001") != string::npos)
                CHECK(l > -20 && r < l - 30 && f.rate == 8000);
            else
                CHECK(r > -20 && l < r - 30 && f.rate == 16000);
        }
    }

    // Off until it is turned on; NEVER can't be
    {
        clean();
        NodeArchive a(log);
        auto c = config();
        c.policy = NodeArchive::Policy::OFF;
        string err;
        CHECK(a.start(c, err));
        CHECK(!a.isEnabled());
        feed(a, two, { { 0, 50 }, { -1, 150 } });
        CHECK(a.list().empty());
        CHECK(a.command({ "on" }, false) == "Not allowed here.\n");
        CHECK(a.command({ "on" }, true) == "Archive on.\n");
        feed(a, two, { { 0, 50 } });
        // Turned off in the middle: the file is finished
        CHECK(a.command({ "off" }, true) == "Archive off.\n");
        feed(a, two, { { 0, 50 } });
        a.stop();
        auto files = a.list();
        CHECK(files.size() == 1);
        if (files.size() == 1)
            CHECK(fabs(files[0].seconds - 1.0) < 0.05);
        const string st = a.command({ }, true);
        cout << st;
        CHECK(st.find("Archive: off") != string::npos);

        NodeArchive n(log);
        c.policy = NodeArchive::Policy::NEVER;
        CHECK(n.start(c, err));
        CHECK(!n.setEnabled(true, err));
        CHECK(n.command({ "on" }, true).find("never") != string::npos);
        string data;
        uint64_t size;
        CHECK(!n.read(files.empty() ? "x.wav" : files[0].name, 0, 100, data, size, err));
        n.stop();
    }

    // A long transmission is split
    {
        clean();
        NodeArchive a(log);
        auto c = config();
        c.maxFileSec = 2;
        string err;
        CHECK(a.start(c, err));
        feed(a, two, { { 0, 150 }, { -1, 150 } });
        a.stop();
        auto files = a.list();
        CHECK(files.size() == 2);
    }

    // Retention: too old, and too much
    {
        clean();
        // A file from 40 days ago, and one being made when the program stopped
        { ofstream f(ADIR + "/2020-01-01-00-00-00-old.wav"); f << string(100, 'x'); }
        struct utimbuf tb = { time(nullptr) - 40 * 86400, time(nullptr) - 40 * 86400 };
        utime((ADIR + "/2020-01-01-00-00-00-old.wav").c_str(), &tb);
        { ofstream f(ADIR + "/.2021-01-01-00-00-00-x.wav.c1.part", ios::binary);
          f << string(48000 * 2, '\0'); }
        NodeArchive a(log);
        auto c = config();
        // About two transmissions of 1.3 s at 8 kHz (~21 KB each)
        c.maxBytes = 45000;
        string err;
        CHECK(a.start(c, err));
        feed(a, two, { { 0, 50 }, { -1, 150 }, { 0, 50 }, { -1, 150 }, { 0, 50 }, { -1, 150 } });
        a.stop();
        auto files = a.list();
        uint64_t total = 0;
        bool old = false, recovered = false;
        for (auto& f : files) {
            total += f.bytes;
            old |= f.name.find("-old") != string::npos;
            recovered |= f.name.find("2021-01-01-00-00-00-x") != string::npos;
        }
        cout << "retention: " << files.size() << " files, " << total << " bytes" << endl;
        CHECK(!old);
        CHECK(total <= 45000);
        CHECK(files.size() == 2);
        // (the recovered one was the oldest of the rest, so it went too)
        CHECK(!recovered);
    }

    // Recovery: what was being made is finished at 48 kHz
    {
        clean();
        { ofstream f(ADIR + "/.2021-01-01-00-00-00-x.wav.c1.part", ios::binary);
          f << string(48000 * 2, '\0'); }
        NodeArchive a(log);
        string err;
        CHECK(a.start(config(), err));
        a.stop();
        auto files = a.list();
        CHECK(files.size() == 1);
        if (files.size() == 1) {
            CHECK(files[0].name == "2021-01-01-00-00-00-x.wav");
            CHECK(files[0].rate == 48000 && fabs(files[0].seconds - 1.0) < 0.01);
        }
    }

    // Reading (downloads), names, the list and delete commands
    {
        clean();
        NodeArchive a(log);
        string err;
        CHECK(a.start(config(), err));
        feed(a, two, { { 0, 50 }, { -1, 150 } });
        a.stop();
        auto files = a.list();
        CHECK(files.size() == 1);
        if (files.size() == 1) {
            string all, part;
            uint64_t size = 0;
            for (uint64_t off = 0; ; off += 7000) {
                CHECK(a.read(files[0].name, off, 7000, part, size, err));
                all += part;
                if (off + part.size() >= size)
                    break;
            }
            ifstream f(ADIR + "/" + files[0].name, ios::binary);
            string want((istreambuf_iterator<char>(f)), istreambuf_iterator<char>());
            CHECK(all == want && size == want.size());
            CHECK(!a.read("../etc/passwd.wav", 0, 10, part, size, err));
            CHECK(!a.read(".hidden.wav", 0, 10, part, size, err));
            CHECK(!a.read("a/b.wav", 0, 10, part, size, err));
            CHECK(!a.read("x.txt", 0, 10, part, size, err));
            const string l = a.command({ "list" }, false);
            cout << l;
            CHECK(l.find(files[0].name) != string::npos && l.find("8000 Hz mono") != string::npos);
            const string j = a.command({ "json", "5" }, false);
            CHECK(j.find("\"list\"") != string::npos && j.find(files[0].name) != string::npos);
            CHECK(a.command({ "delete", files[0].name }, false) == "Not allowed here.\n");
            CHECK(a.command({ "delete", files[0].name }, true) == files[0].name + " deleted.\n");
            CHECK(a.list().empty());
        }
    }

    // Settings
    {
        map<string, string> env = { { "ARCHIVE", "on" }, { "ARCHIVE_MODE", "continuous" },
            { "ARCHIVE_FORMAT", "8k" }, { "ARCHIVE_MAX_MB", "100" }, { "ARCHIVE_GAP_MS", "250" } };
        auto get = [&](const string& n) { return env.count(n) ? env[n] : string(); };
        NodeArchive::Config c;
        string err;
        CHECK(NodeArchive::configFrom(get, "1999", c, err));
        CHECK(c.policy == NodeArchive::Policy::ON && c.mode == NodeArchive::Mode::CONTINUOUS);
        CHECK(c.format == NodeArchive::Format::RATE_8K && c.maxBytes == 100000000 && c.gapMs == 250);
        CHECK(c.dir == "/var/lib/amp-hub/recordings/1999");
        env["ARCHIVE_FORMAT"] = "mp3";
        CHECK(!NodeArchive::configFrom(get, "1999", c, err) && !err.empty());
        cout << "bad setting: " << err << endl;
    }

    clean();
    rmdir(ADIR.c_str());
    if (failures) {
        cout << failures << " failure(s)" << endl;
        return 1;
    }
    cout << "All node archive tests passed" << endl;
    return 0;
}
