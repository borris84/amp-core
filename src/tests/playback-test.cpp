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
 * Tests for PlaybackQueue (immediate and held files, the lead-in, strings
 * played back to back) and the playback commands.
 */
#include <sys/stat.h>
#include <unistd.h>

#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

#include "kc1fsz-tools/linux/MTLog.h"

#include "amp/Ampersand.h"
#include "AudioFile.h"
#include "PlaybackQueue.h"
#include "NodeCommands.h"

using namespace std;
using namespace kc1fsz;
using namespace kc1fsz::amp;

static const string DIR = "/tmp/amp-playback-test";

static void put16(vector<uint8_t>& v, uint16_t x) { v.push_back(x & 0xff); v.push_back(x >> 8); }
static void put32(vector<uint8_t>& v, uint32_t x) { put16(v, x & 0xffff); put16(v, x >> 16); }

static void writeFile(const string& path, const vector<uint8_t>& d) {
    FILE* f = fopen(path.c_str(), "wb");
    assert(f);
    fwrite(d.data(), 1, d.size(), f);
    fclose(f);
}

// A tone, all samples the same "marker" amplitude so a tick can be told apart
static vector<uint8_t> raw(unsigned rate, double seconds, int16_t level) {
    vector<uint8_t> d;
    for (size_t i = 0; i < (size_t)(rate * seconds); i++)
        put16(d, (uint16_t)(int16_t)(level * sin(2 * M_PI * 1000.0 * i / rate)));
    return d;
}

static vector<uint8_t> wav(unsigned rate, unsigned channels, double seconds, int16_t level) {
    vector<uint8_t> body;
    for (size_t i = 0; i < (size_t)(rate * seconds); i++)
        for (unsigned c = 0; c < channels; c++)
            put16(body, (uint16_t)(int16_t)(level * sin(2 * M_PI * 1000.0 * i / rate)));
    vector<uint8_t> w;
    w.insert(w.end(), { 'R','I','F','F' }); put32(w, 36 + body.size());
    w.insert(w.end(), { 'W','A','V','E','f','m','t',' ' }); put32(w, 16);
    put16(w, 1); put16(w, channels); put32(w, rate); put32(w, rate * channels * 2);
    put16(w, channels * 2); put16(w, 16);
    w.insert(w.end(), { 'd','a','t','a' }); put32(w, body.size());
    w.insert(w.end(), body.begin(), body.end());
    return w;
}

static int peak(const int16_t* f) {
    int p = 0;
    for (unsigned i = 0; i < BLOCK_SIZE_48K; i++)
        p = max(p, abs((int)f[i]));
    return p;
}

// What a tick produced: 'x' nothing, '.' silence (lead-in), 'A'/'B'/.. by level
struct Tape {
    string s;
    void tick(PlaybackQueue& q, bool busy) {
        int16_t f[BLOCK_SIZE_48K];
        if (!q.tick(busy, f)) { s += 'x'; return; }
        int p = peak(f);
        if (p < 100) s += '.';
        // Levels are 1000 * n for file n (A=1)
        else s += (char)('A' + (p + 500) / 1000 - 1);
    }
    void run(PlaybackQueue& q, bool busy, unsigned n) { for (unsigned i = 0; i < n; i++) tick(q, busy); }
};

static string rle(const string& s) {
    string r;
    for (size_t i = 0; i < s.size();) {
        size_t j = i;
        while (j < s.size() && s[j] == s[i]) j++;
        r += s[i] + to_string(j - i) + " ";
        i = j;
    }
    return r;
}

static void settle() { this_thread::sleep_for(chrono::milliseconds(150)); }

int main(int, const char**) {

    MTLog log;
    mkdir(DIR.c_str(), 0755);
    // A: 0.5 s .wav 44.1K stereo, B: 0.3 s .sln16, C: 0.2 s .sln (8K), D: 0.4 s .sln48
    writeFile(DIR + "/a.wav", wav(44100, 2, 0.5, 1000));
    writeFile(DIR + "/b.sln16", raw(16000, 0.3, 2000));
    writeFile(DIR + "/c.sln", raw(8000, 0.2, 3000));
    writeFile(DIR + "/d.sln48", raw(48000, 0.4, 4000));
    // Both: the .sln48 wins
    writeFile(DIR + "/e.sln48", raw(48000, 0.1, 5000));
    writeFile(DIR + "/e.wav", wav(8000, 1, 0.1, 6000));
    writeFile(DIR + "/notes.txt", { 'h', 'i' });

    // ----- Finding files
    {
        string err;
        assert(AudioFileReader::resolve(DIR + "/a", err) == DIR + "/a.wav");
        assert(AudioFileReader::resolve(DIR + "/e", err) == DIR + "/e.sln48");
        assert(AudioFileReader::resolve(DIR + "/e.wav", err) == DIR + "/e.wav");
        assert(AudioFileReader::resolve(DIR + "/nope", err).empty());
        cout << "Missing: " << err << endl;
        assert(AudioFileReader::resolve(DIR + "/notes.txt", err).empty());
        cout << "Wrong type: " << err << endl;
        assert(AudioFileReader::resolve(DIR + "/x.wav", err).empty());
    }

    // ----- One immediate file, then a held one that waits for quiet
    {
        PlaybackQueue q(log);
        q.setDirectory(DIR);
        q.setLeadInMs(100);  // 5 frames
        q.setIdleMs(200);    // 10 frames
        q.start();
        string reply;
        assert(q.add({ { "a", false }, { "b", true } }, reply));
        cout << reply;
        assert(q.size() == 2);
        settle();
        Tape t;
        // Somebody is talking the whole time: A plays anyway, B waits
        t.run(q, true, 50);
        cout << rle(t.s) << endl;
        assert(t.s.substr(0, 5) == ".....");
        // 0.5 s = 25 frames (the very first and last are a little quieter
        // from the band limit, so allow them either way)
        assert(t.s.substr(6, 23) == string(23, 'A'));
        assert(t.s.substr(30) == string(20, 'x'));
        string st = q.status();
        cout << st;
        assert(st.find("Held:") != string::npos);
        // Quiet: after 10 frames B starts, with a lead-in of its own
        Tape u;
        u.run(q, false, 40);
        cout << rle(u.s) << endl;
        assert(u.s.substr(0, 9) == string(9, 'x'));
        assert(u.s.substr(9, 5) == ".....");
        assert(u.s.substr(15, 13) == string(13, 'B'));
        assert(q.size() == 0);
        assert(q.status() == "Nothing is playing.\n");
    }

    // ----- Countdown then announcement with the channel clear: the held
    // part follows straight on (no lead-in, no gap)
    {
        PlaybackQueue q(log);
        q.setDirectory(DIR);
        q.setLeadInMs(100);
        q.setIdleMs(200);
        q.start();
        string reply;
        assert(q.add({ { "c", false }, { "b", true }, { "d", true } }, reply));
        settle();
        Tape t;
        // Quiet for long enough already
        t.run(q, false, 60);
        cout << rle(t.s) << endl;
        // .....CCCCCCCCCC BBBBBBBBBBBBBBB DDDDDDDDDDDDDDDDDDDD then nothing
        size_t c0 = t.s.find('C'), b0 = t.s.find('B'), d0 = t.s.find('D');
        assert(t.s.substr(0, 5) == ".....");
        assert(c0 == 5 && b0 != string::npos && d0 != string::npos);
        // No gap anywhere from the lead-in to the end of D
        size_t end = t.s.find('x');
        assert(end == 5 + 10 + 15 + 20);
        assert(t.s.substr(end) == string(t.s.size() - end, 'x'));
    }

    // ----- The held files of one request wait while someone talks, but an
    // immediate file from a later request plays right away
    {
        PlaybackQueue q(log);
        q.setDirectory(DIR);
        q.setLeadInMs(0);
        q.setIdleMs(100);
        q.start();
        string reply;
        assert(q.add({ { "b", true } }, reply));
        settle();
        Tape t;
        t.run(q, true, 10);
        assert(t.s == string(10, 'x'));
        assert(q.add({ { "c", false } }, reply));
        settle();
        t.run(q, true, 15);
        cout << rle(t.s) << endl;
        assert(t.s.substr(10, 10) == string(10, 'C'));
        assert(t.s.substr(20) == string(5, 'x'));
        // Two held requests: each waits for quiet, the second follows the
        // first straight on since the channel stays clear
        assert(q.add({ { "d", true } }, reply));
        settle();
        Tape u;
        u.run(q, false, 50);
        cout << rle(u.s) << endl;
        assert(u.s == string(4, 'x') + string(15, 'B') + string(20, 'D') + string(11, 'x'));
    }

    // ----- Somebody keys up in the middle of a held string: it keeps going
    {
        PlaybackQueue q(log);
        q.setDirectory(DIR);
        q.setLeadInMs(0);
        q.setIdleMs(0);
        q.start();
        string reply;
        assert(q.add({ { "-h-test-unused", false } }, reply) == false);
        cout << reply;
        assert(q.size() == 0);
        assert(q.add({ { "b", true }, { "c", true } }, reply));
        settle();
        Tape t;
        t.run(q, false, 3);
        t.run(q, true, 30);
        cout << rle(t.s) << endl;
        assert(t.s.substr(0, 25) == string(15, 'B') + string(10, 'C'));
    }

    // ----- A bad name leaves the whole request out; stop empties the queue
    {
        PlaybackQueue q(log);
        q.setDirectory(DIR);
        q.start();
        string reply;
        assert(!q.add({ { "a", false }, { "nope", true } }, reply));
        cout << reply;
        assert(q.size() == 0);
        assert(q.add({ { DIR + "/a.wav", false }, { "d", true } }, reply));
        assert(q.size() == 2);
        assert(q.clear() == 2);
        int16_t f[BLOCK_SIZE_48K];
        assert(!q.tick(false, f));
    }

    // ----- A long file is read as it plays (not all at once)
    {
        writeFile(DIR + "/long.sln16", raw(16000, 30.0, 1000));
        PlaybackQueue q(log);
        q.setDirectory(DIR);
        q.setLeadInMs(0);
        q.start();
        string reply;
        assert(q.add({ { "long", false } }, reply));
        cout << reply;
        settle();
        Tape t;
        for (unsigned i = 0; i < 1500; i++) {
            t.tick(q, false);
            // A little slower than real time is fine, a lot faster would
            // run past what has been read
            if (i % 5 == 0)
                this_thread::sleep_for(chrono::milliseconds(2));
        }
        assert(t.s.find('.') == string::npos || t.s.find('.') > 1490);
        assert(t.s.find('x') == string::npos);
    }

    // ----- The commands
    {
        PlaybackQueue q(log);
        q.setDirectory(DIR);
        q.start();
        StatsCounters counters;
        NodeCommands cmds("61057", counters, time(nullptr));
        string r = cmds.execute("playback");
        assert(r.find("isn't available") != string::npos);
        cmds.setPlayback(&q, true);
        assert(cmds.execute("help").find("rpt playback") != string::npos);
        assert(cmds.execute("playback") == "Nothing is playing.\n");
        r = cmds.execute("rpt playback 61057 a -h b d");
        cout << r;
        assert(r.find("Playing now: " + DIR + "/a.wav") != string::npos);
        assert(r.find("Held until the channel is clear: " + DIR + "/b.sln16") != string::npos);
        assert(r.find("Held until the channel is clear: " + DIR + "/d.sln48") != string::npos);
        assert(q.size() == 3);
        r = cmds.execute("playback status");
        cout << r;
        assert(r.find("Held:") != string::npos);
        r = cmds.execute("playback stop");
        cout << r;
        assert(r == "Stopped (3 files taken away).\n");
        assert(cmds.execute("playback stop") == "Nothing was playing.\n");
        // Asterisk style, -h first
        r = cmds.execute("playback -h 61057 c");
        assert(r.find("Held until") != string::npos);
        q.clear();
        assert(cmds.execute("rpt playback 999 a").find("Unknown node number 999") == 0);
        assert(cmds.execute("rpt playback 61057").find("Usage") == 0);
        assert(cmds.execute("rpt playback 61057 -x a").find("Unknown option -x") == 0);
        r = cmds.execute("rpt playback 61057 a nope");
        cout << r;
        assert(r.find("Nothing was queued") != string::npos);
        assert(q.size() == 0);
        // Not through a socket that anyone can write to
        cmds.setPlayback(&q, false);
        assert(cmds.execute("rpt playback 61057 a").find("can't be used") != string::npos);
        assert(cmds.execute("playback stop").find("can't be used") != string::npos);
        assert(cmds.execute("playback") == "Nothing is playing.\n");
    }

    // Speech for everybody: waits for the channel to be clear, is left out when that takes too
    // long, and what is being said isn't cut off by that
    {
        PlaybackQueue q(log);
        q.setLeadInMs(0);
        q.setIdleMs(100);
        int16_t out[BLOCK_SIZE_48K];
        const vector<int16_t> a(BLOCK_SIZE_48K * 20 + 1, 1000), b(BLOCK_SIZE_48K, 2000);
        assert(!q.addHeld("none", {}, 0));
        assert(q.addHeld("a", a, 400) && q.addHeld("b", b, 1000));
        for (int i = 0; i < 5; i++)
            assert(!q.tick(true, out));
        int n = 0, last = 0;
        for (int i = 0; i < 40; i++)
            if (q.tick(false, out)) {
                n++;
                last = out[0];
            }
        // (21 frames of a, 1 of b)
        assert(n == 22 && last == 2000 && q.size() == 0);
        assert(q.addHeld("c", b, 200));
        for (int i = 0; i < 11; i++)
            assert(!q.tick(true, out));
        assert(q.size() == 0);
    }

    cout << "All playback tests passed" << endl;
    return 0;
}
