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
 * Tests for the streaming pieces that don't need a network: the limiter,
 * the stereo placement and mixing, the MP3 encoder and the settings.
 */
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <map>
#include <string>
#include <vector>

#include "amp/Ampersand.h"
#include "BrickWallLimiter.h"
#include "StreamMixer.h"
#include "StreamService.h"
#include "Mp3Encoder.h"

using namespace std;
using namespace kc1fsz;
using namespace kc1fsz::amp;

static const double CEILING = 32768.0 * pow(10.0, -0.1 / 20.0);

#define CHECK(cond) do { if (!(cond)) { \
    cout << "FAILED line " << __LINE__ << ": " #cond << endl; exit(1); } } while (0)

static void testLimiter() {
    BrickWallLimiter lim(1);
    CHECK(fabs(lim.getCeiling() - CEILING) < 1.0 && lim.getCeiling() <= CEILING);

    // Quiet audio passes through unchanged (after the delay)
    {
        vector<float> x(4800), y;
        for (unsigned i = 0; i < x.size(); i++)
            x[i] = 20000.0f * sin(2 * M_PI * 1000 * i / 48000.0);
        y = x;
        float* ch[1] = { y.data() };
        lim.process(ch, y.size());
        double maxErr = 0;
        for (unsigned i = BrickWallLimiter::LOOKAHEAD; i < x.size(); i++)
            maxErr = max(maxErr, (double)fabs(y[i] - x[i - BrickWallLimiter::LOOKAHEAD]));
        cout << "limiter: quiet audio max error " << maxErr << endl;
        CHECK(maxErr < 0.01);
        CHECK(lim.takeMinGain() == 1.0f);
    }

    // A sine 5 dB over full scale
    {
        BrickWallLimiter l(1);
        vector<float> y(48000);
        for (unsigned i = 0; i < y.size(); i++)
            y[i] = 60000.0f * sin(2 * M_PI * 1000 * i / 48000.0);
        float* ch[1] = { y.data() };
        l.process(ch, y.size());
        float peak = 0;
        for (float v : y)
            peak = max(peak, fabs(v));
        cout << "limiter: sine peak " << peak << " (ceiling " << CEILING << ")" << endl;
        CHECK(peak <= CEILING + 0.01);
        // It is a limiter not a clipper: the level settles right under the ceiling
        float late = 0;
        for (unsigned i = 24000; i < y.size(); i++)
            late = max(late, fabs(y[i]));
        CHECK(late > CEILING * 0.97);
    }

    // One huge impulse, then the level has to come back
    {
        BrickWallLimiter l(1);
        vector<float> y(48000, 0.0f), x;
        for (unsigned i = 0; i < y.size(); i++)
            y[i] = 5000.0f * sin(2 * M_PI * 300 * i / 48000.0);
        y[10000] = 200000.0f;
        x = y;
        float* ch[1] = { y.data() };
        l.process(ch, y.size());
        float peak = 0;
        for (float v : y)
            peak = max(peak, fabs(v));
        CHECK(peak <= CEILING + 0.01);
        // 100ms release: well recovered after 300 ms
        double maxErr = 0;
        for (unsigned i = 10000 + 14400; i < 48000; i++)
            maxErr = max(maxErr, (double)fabs(y[i] - x[i - BrickWallLimiter::LOOKAHEAD]));
        cout << "limiter: after the impulse, max error " << maxErr << endl;
        CHECK(maxErr < 1.0);
    }

    // Loud noise: nothing gets through
    {
        BrickWallLimiter l(1);
        vector<float> y(96000);
        unsigned seed = 1;
        for (auto& v : y) {
            seed = seed * 1664525u + 1013904223u;
            v = ((int)(seed >> 8) % 100000) - 50000.0f;
        }
        float* ch[1] = { y.data() };
        l.process(ch, y.size());
        float peak = 0;
        for (float v : y)
            peak = max(peak, fabs(v));
        CHECK(peak <= CEILING + 0.01);
    }

    // Stereo is linked: the image doesn't move
    {
        BrickWallLimiter l(2);
        vector<float> a(9600), b(9600);
        for (unsigned i = 0; i < a.size(); i++) {
            a[i] = 70000.0f * sin(2 * M_PI * 500 * i / 48000.0);
            b[i] = 0.25f * a[i];
        }
        float* ch[2] = { a.data(), b.data() };
        l.process(ch, a.size());
        float pa = 0, pb = 0;
        for (unsigned i = 4800; i < a.size(); i++) {
            pa = max(pa, fabs(a[i]));
            pb = max(pb, fabs(b[i]));
        }
        CHECK(pa <= CEILING + 0.01);
        cout << "limiter: stereo peaks " << pa << " " << pb << endl;
        CHECK(fabs(pb / pa - 0.25) < 0.01);
    }
}

static double angleToPos(float l, float r) {
    return 4.0 * atan2(r, l) / M_PI - 1.0;
}

static void testPan() {
    struct Case { unsigned slot; double pos; };
    // 1st: centre, 2nd: 100% L, 3rd: 100% R, 4th: 50% L, 5th: 50% R, 
    // 6th: 33% L, 7th: 33% R
    const Case cases[] = { {0, 0}, {1, -1}, {2, 1}, {3, -0.5}, {4, 0.5}, 
        {5, -1.0 / 3}, {6, 1.0 / 3}, {7, -0.25}, {8, 0.25}, {9, -0.2}, {10, 0.2} };
    for (const auto& c : cases) {
        float l, r;
        StreamMixer::panGains(c.slot, l, r);
        cout << "pan: call " << (c.slot + 1) << " L " << l << " R " << r << endl;
        CHECK(fabs(l * l + r * r - 1.0) < 1e-5);
        CHECK(fabs(angleToPos(l, r) - c.pos) < 1e-4);
    }
    float l, r;
    StreamMixer::panGains(0, l, r);
    CHECK(fabs(l - r) < 1e-6);
    StreamMixer::panGains(1, l, r);
    CHECK(fabs(l - 1.0) < 1e-6 && fabs(r) < 1e-6);
    StreamMixer::panGains(2, l, r);
    CHECK(fabs(r - 1.0) < 1e-6 && fabs(l) < 1e-6);
}

static void testMixer() {

    StreamMixer mixer;
    vector<int16_t> monoOut, stereoOut;
    unsigned monoCalls = 0, stereoCalls = 0;
    mixer.addMonoSink([&](const int16_t* p, unsigned n) { 
        CHECK(n == BLOCK_SIZE_48K); monoOut.assign(p, p + n); monoCalls++; });
    mixer.addStereoSink([&](const int16_t* p, unsigned n) { 
        CHECK(n == BLOCK_SIZE_48K); stereoOut.assign(p, p + 2 * n); stereoCalls++; });

    // Constant levels so that each call is easy to follow
    vector<int16_t> blocks[8];
    const int levels[8] = { 1000, 2000, 3000, 4000, 5000, 6000, 7000, 8000 };
    for (unsigned i = 0; i < 8; i++)
        blocks[i].assign(BLOCK_SIZE_48K, (int16_t)levels[i]);
    vector<int16_t> half(BLOCK_SIZE_48K, 500);

    auto run = [&](vector<BridgeTapSource> src) {
        // A few ticks so the limiter's delay has gone through
        for (int i = 0; i < 3; i++)
            mixer.tapAudio(src.data(), src.size());
    };
    // Last sample of the last frame: (left, right, mono)
    auto level = [&](double& l, double& r, double& m) {
        l = stereoOut[2 * (BLOCK_SIZE_48K - 1)];
        r = stereoOut[2 * (BLOCK_SIZE_48K - 1) + 1];
        m = monoOut[BLOCK_SIZE_48K - 1];
    };
    double l, r, m;
    const double c = 1.0 / sqrt(2.0);

    // One call: centre
    run({ { 10, blocks[0].data(), nullptr } });
    level(l, r, m);
    cout << "mixer: 1 call L " << l << " R " << r << " mono " << m << endl;
    CHECK(fabs(l - 1000 * c) <= 1 && fabs(r - 1000 * c) <= 1 && m == 1000);

    // Two calls: the new one is 100% left
    run({ { 10, blocks[0].data(), nullptr }, { 11, blocks[1].data(), nullptr } });
    level(l, r, m);
    CHECK(fabs(l - (1000 * c + 2000)) <= 1 && fabs(r - 1000 * c) <= 1 && m == 3000);

    // Three: 100% right
    run({ { 10, blocks[0].data(), nullptr }, { 11, blocks[1].data(), nullptr },
          { 12, blocks[2].data(), nullptr } });
    level(l, r, m);
    CHECK(fabs(l - (1000 * c + 2000)) <= 1 && fabs(r - (1000 * c + 3000)) <= 1);

    // A call with no audio still holds its place, and audio from two blocks 
    // is added
    run({ { 10, blocks[0].data(), nullptr }, { 11, nullptr, nullptr },
          { 12, blocks[2].data(), half.data() } });
    level(l, r, m);
    CHECK(fabs(l - 1000 * c) <= 1 && fabs(r - (1000 * c + 3500)) <= 1 && m == 4500);

    // Four: 50% left (the first call is still in the centre)
    run({ { 10, blocks[0].data(), nullptr }, { 11, blocks[1].data(), nullptr },
          { 12, blocks[2].data(), nullptr }, { 13, blocks[3].data(), nullptr } });
    level(l, r, m);
    const double g4l = cos(M_PI / 8), g4r = sin(M_PI / 8);
    CHECK(fabs(l - (1000 * c + 2000 + 4000 * g4l)) <= 1.5);
    CHECK(fabs(r - (1000 * c + 3000 + 4000 * g4r)) <= 1.5);

    // The first call hangs up: the next one to arrive takes the centre, and 
    // the others stay where they are
    run({ { 11, blocks[1].data(), nullptr }, { 12, blocks[2].data(), nullptr }, 
          { 13, blocks[3].data(), nullptr } });
    level(l, r, m);
    CHECK(fabs(l - (2000 + 4000 * g4l)) <= 1.5);
    CHECK(fabs(r - (3000 + 4000 * g4r)) <= 1.5);
    run({ { 11, blocks[1].data(), nullptr }, { 12, blocks[2].data(), nullptr }, 
          { 13, blocks[3].data(), nullptr }, { 14, blocks[4].data(), nullptr } });
    level(l, r, m);
    cout << "mixer: 5th arrival into the free centre L " << l << " R " << r << endl;
    CHECK(fabs(l - (2000 + 4000 * g4l + 5000 * c)) <= 1.5);
    CHECK(fabs(r - (3000 + 4000 * g4r + 5000 * c)) <= 1.5);

    // Nobody: silence, and the sinks still get a frame every tick
    const unsigned before = stereoCalls;
    run({});
    CHECK(stereoCalls == before + 3 && monoCalls == stereoCalls);
    level(l, r, m);
    CHECK(l == 0 && r == 0 && m == 0);

    // Seven loud calls: the sum is way out of range but nothing clips
    {
        StreamMixer m2;
        int16_t peakMono = 0, peakL = 0, peakR = 0;
        m2.addMonoSink([&](const int16_t* p, unsigned n) { 
            for (unsigned i = 0; i < n; i++) peakMono = max(peakMono, (int16_t)abs(p[i])); });
        m2.addStereoSink([&](const int16_t* p, unsigned n) { 
            for (unsigned i = 0; i < n; i++) {
                peakL = max(peakL, (int16_t)abs(p[2 * i]));
                peakR = max(peakR, (int16_t)abs(p[2 * i + 1])); } });
        vector<int16_t> t[7];
        uint64_t n = 0;
        for (int tick = 0; tick < 100; tick++) {
            BridgeTapSource src[7];
            for (unsigned k = 0; k < 7; k++) {
                if (tick == 0) t[k].resize(BLOCK_SIZE_48K);
                for (unsigned i = 0; i < BLOCK_SIZE_48K; i++)
                    t[k][i] = (int16_t)(26000 * sin(2 * M_PI * (400 + 90 * k) * (n + i) / 48000.0));
                src[k] = { 100 + k, t[k].data(), nullptr };
            }
            n += BLOCK_SIZE_48K;
            m2.tapAudio(src, 7);
        }
        cout << "mixer: 7 loud calls, peaks mono " << peakMono << " L " << peakL << " R " << peakR << endl;
        CHECK(peakMono <= CEILING && peakL <= CEILING && peakR <= CEILING + 0.01);
        CHECK(peakMono > 20000);
        CHECK(m2.takeMinLimiterGain() < 0.6f);
    }
}

// ----- MP3 ----------------------------------------------------------------

struct Mp3Info {
    unsigned frames = 0;
    unsigned sampleRate = 0, kbps = 0, mode = 99;
    string version;
    bool consistent = true;
    size_t bytes = 0;
};

static Mp3Info parseMp3(const vector<uint8_t>& d) {
    static const unsigned BR_V1L3[16] = { 0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 0 };
    static const unsigned BR_V2L3[16] = { 0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0 };
    static const unsigned SR_V1[4] = { 44100, 48000, 32000, 0 };
    Mp3Info info;
    size_t i = 0;
    while (i + 4 <= d.size()) {
        if (d[i] != 0xff || (d[i + 1] & 0xe0) != 0xe0) {
            info.consistent = false;
            break;
        }
        const unsigned ver = (d[i + 1] >> 3) & 3;     // 3 = MPEG1, 2 = MPEG2, 0 = MPEG2.5
        const unsigned layer = (d[i + 1] >> 1) & 3;   // 1 = layer III
        const unsigned bri = d[i + 2] >> 4;
        const unsigned sri = (d[i + 2] >> 2) & 3;
        const unsigned pad = (d[i + 2] >> 1) & 1;
        const unsigned mode = d[i + 3] >> 6;
        if (layer != 1 || ver == 1 || sri == 3 || bri == 0 || bri == 15) {
            info.consistent = false;
            break;
        }
        unsigned sr = SR_V1[sri];
        if (ver == 2) sr /= 2;
        if (ver == 0) sr /= 4;
        const unsigned kbps = ver == 3 ? BR_V1L3[bri] : BR_V2L3[bri];
        const unsigned len = (ver == 3 ? 144 : 72) * kbps * 1000 / sr + pad;
        if (info.frames == 0) {
            info.sampleRate = sr;
            info.kbps = kbps;
            info.mode = mode;
            info.version = ver == 3 ? "MPEG1" : ver == 2 ? "MPEG2" : "MPEG2.5";
        } else if (sr != info.sampleRate || kbps != info.kbps || mode != info.mode) {
            info.consistent = false;
        }
        if (i + len > d.size())
            break;
        i += len;
        info.frames++;
    }
    info.bytes = i;
    return info;
}

static void testEncoder() {
    struct Case { unsigned rate, channels, kbps; const char* version; };
    const Case cases[] = {
        { 48000, 1, 64, "MPEG1" }, { 48000, 2, 128, "MPEG1" }, 
        { 16000, 1, 32, "MPEG2" }, { 8000, 1, 16, "MPEG2.5" },
        { 8000, 2, 32, "MPEG2.5" } };
    for (const auto& c : cases) {
        Mp3Encoder enc;
        string err;
        CHECK(enc.init(c.rate, c.channels, c.kbps, err));
        CHECK(enc.getActualBitrateKbps() == c.kbps);
        vector<uint8_t> mp3;
        const unsigned seconds = 4;
        for (unsigned f = 0; f < seconds * 50; f++) {
            int16_t pcm[BLOCK_SIZE_48K * 2];
            for (unsigned i = 0; i < BLOCK_SIZE_48K; i++) {
                int16_t v = (int16_t)(8000 * sin(2 * M_PI * 1000 * (f * BLOCK_SIZE_48K + i) / 48000.0));
                for (unsigned ch = 0; ch < c.channels; ch++)
                    pcm[i * c.channels + ch] = v;
            }
            enc.encode(pcm, mp3);
        }
        Mp3Info info = parseMp3(mp3);
        cout << "mp3 " << c.rate << " Hz " << c.channels << " ch " << c.kbps << " kbps: " 
             << info.version << " " << info.sampleRate << " Hz " << info.kbps << " kbps mode " 
             << info.mode << ", " << info.frames << " frames, " << mp3.size() << " bytes" << endl;
        CHECK(info.consistent);
        CHECK(info.version == c.version);
        CHECK(info.sampleRate == c.rate);
        CHECK(info.kbps == c.kbps);
        CHECK(c.channels == 1 ? info.mode == 3 : info.mode != 3);
        // The data rate matches what was asked for
        const double expect = c.kbps * 125.0 * seconds;
        CHECK(fabs(info.bytes - expect) < expect * 0.1);
    }
    // Things that can't work
    Mp3Encoder e;
    string err;
    CHECK(!e.init(44100, 1, 64, err));
    CHECK(!e.init(48000, 3, 64, err));
    CHECK(!e.init(48000, 1, 1000, err));
    // LAME rounds the rate to one that is valid
    Mp3Encoder e2;
    CHECK(e2.init(8000, 1, 100, err));
    cout << "mp3: 100 kbps at 8 kHz becomes " << e2.getActualBitrateKbps() << " kbps" << endl;
    CHECK(e2.getActualBitrateKbps() <= 64);
}

static void testConfig() {
    map<string, string> env = {
        { "AMP_ICECAST_1_HOST", "audio1.broadcastify.com" },
        { "AMP_ICECAST_1_PORT", "80" },
        { "AMP_ICECAST_1_MOUNT", "abc123" },
        { "AMP_ICECAST_1_PASSWORD", "pw1" },
        { "AMP_ICECAST_1_RATE", "8000" },
        { "AMP_ICECAST_1_BITRATE", "16" },
        { "AMP_ICECAST_1_PROTOCOL", "xaudiocast" },
        { "AMP_ICECAST_2_HOST", "ice.example.com" },
        { "AMP_ICECAST_2_PASSWORD", "pw2" },
        { "AMP_ICECAST_2_CHANNELS", "2" },
        { "AMP_ICECAST_2_BITRATE", "128" },
        { "AMP_ICECAST_2_TLS", "on" },
        { "AMP_ICECAST_2_PUBLIC", "OFF" },
        { "AMP_ICECAST_2_NAME", "Mine" },
        // Bad: wrong rate
        { "AMP_ICECAST_3_HOST", "x" }, { "AMP_ICECAST_3_PASSWORD", "p" }, 
        { "AMP_ICECAST_3_RATE", "44100" },
        // Bad: no password
        { "AMP_ICECAST_4_HOST", "y" },
        // Bad: not a number
        { "AMP_ICECAST_5_HOST", "z" }, { "AMP_ICECAST_5_PASSWORD", "p" }, 
        { "AMP_ICECAST_5_BITRATE", "fast" },
        // No host: not configured
        { "AMP_ICECAST_6_PASSWORD", "p" }
    };
    vector<string> errors;
    auto cfgs = StreamService::parseConfig(
        [&](const char* n) { auto it = env.find(n); return it == env.end() ? nullptr : it->second.c_str(); },
        "Default name", errors);
    for (const auto& e : errors)
        cout << "config error (expected): " << e << endl;
    CHECK(cfgs.size() == 2);
    CHECK(errors.size() == 3);
    CHECK(cfgs[0].host == "audio1.broadcastify.com" && cfgs[0].port == 80);
    CHECK(cfgs[0].mount == "/abc123" && cfgs[0].sampleRate == 8000);
    CHECK(cfgs[0].bitrateKbps == 16 && cfgs[0].channels == 1);
    CHECK(cfgs[0].protocol == "XAUDIOCAST" && cfgs[0].user == "source");
    CHECK(cfgs[0].name == "Default name" && !cfgs[0].tls);
    CHECK(cfgs[1].port == 8000 && cfgs[1].mount == "/stream" && cfgs[1].tls);
    CHECK(cfgs[1].channels == 2 && cfgs[1].sampleRate == 48000 && cfgs[1].name == "Mine");
    CHECK(cfgs[0].label != cfgs[1].label);

    // Nothing set, nothing started
    errors.clear();
    CHECK(StreamService::parseConfig([](const char*) { return (const char*)nullptr; }, 
        "x", errors).empty() && errors.empty());
}

// Fixed stereo positions for some nodes (AMP_STREAM_POSITIONS)
static void testFixedPositions() {
    vector<string> errs;
    auto pos = StreamMixer::parsePositions("506310:-100, 506311=100; 506315:0,506312:-50 506313:50 506314:25", errs);
    CHECK(errs.empty() && pos.size() == 6);
    CHECK(fabs(pos["506310"] + 1) < 1e-6 && fabs(pos["506314"] - 0.25) < 1e-6);
    errs.clear();
    pos = StreamMixer::parsePositions("x:200,506310,bad!node:1,1999:-12.5", errs);
    for (auto& e : errs) cout << "positions (expected): " << e << endl;
    CHECK(errs.size() == 3 && pos.size() == 1 && fabs(pos["1999"] + 0.125) < 1e-6);

    StreamMixer mixer;
    vector<int16_t> out;
    mixer.addStereoSink([&](const int16_t* p, unsigned n) { out.assign(p, p + 2 * n); });
    mixer.setPositions(StreamMixer::parsePositions(
        "506310:-100,506311:100,506315:0,506312:-50,506313:50,506314:25", errs));
    vector<int16_t> loud(BLOCK_SIZE_48K, 8000);
    struct Src { unsigned id; const char* name; };
    // Where one source is heard (-1 left .. 1 right), with all of them connected
    auto where = [&](const vector<Src>& srcs, unsigned which) {
        vector<BridgeTapSource> v;
        for (const auto& x : srcs) {
            BridgeTapSource b;
            b.id = x.id; b.name = x.name; b.b = nullptr;
            b.a = (x.id == which) ? loud.data() : nullptr;
            v.push_back(b);
        }
        for (int i = 0; i < 3; i++)
            mixer.tapAudio(v.data(), v.size());
        const double l = out[2 * (BLOCK_SIZE_48K - 1)], r = out[2 * (BLOCK_SIZE_48K - 1) + 1];
        return atan2(r, l) * 4 / M_PI - 1;
    };
    auto near = [](double a, double b) { return fabs(a - b) < 0.01; };

    // 506312 (fixed half left) and 2000 (not fixed): 2000 takes the centre, since 
    // 506315 (fixed centre) isn't there
    vector<Src> s1 = { { 1, "506312" }, { 2, "2000" } };
    double p12 = where(s1, 1), p2000 = where(s1, 2);
    cout << "fixed: 506312 at " << p12 << ", 2000 at " << p2000 << endl;
    CHECK(near(p12, -0.5) && near(p2000, 0));
    // 506315 connects: it gets the centre and 2000 moves to the next free place
    // (hard left: 506310, whose place that is, isn't connected)
    vector<Src> s2 = { { 1, "506312" }, { 2, "2000" }, { 3, "506315" } };
    double p15 = where(s2, 3);
    p2000 = where(s2, 2);
    cout << "fixed: 506315 at " << p15 << ", 2000 moved to " << p2000 << endl;
    CHECK(near(p15, 0) && near(p2000, -1));
    // Another node that isn't fixed goes to the next free place: hard right
    vector<Src> s3 = { { 1, "506312" }, { 2, "2000" }, { 3, "506315" }, { 4, "2001" } };
    double p2001 = where(s3, 4);
    CHECK(near(p2001, 1) && near(where(s3, 2), -1));
    // 506310 connects: hard left is its place, so 2000 moves on again
    vector<Src> s4 = { { 1, "506312" }, { 2, "2000" }, { 3, "506315" }, { 4, "2001" }, { 5, "506310" } };
    double p10 = where(s4, 5);
    p2000 = where(s4, 2);
    cout << "fixed: 506310 at " << p10 << ", 2000 moved to " << p2000 << ", 2001 at " << where(s4, 4) << endl;
    CHECK(near(p10, -1) && !near(p2000, -1) && !near(p2000, 0) && !near(p2000, 1) && !near(p2000, -0.5));
    CHECK(near(where(s4, 4), 1));
    // 506315 goes: a new node can have the centre again
    vector<Src> s5 = { { 1, "506312" }, { 2, "2000" }, { 4, "2001" }, { 5, "506310" }, { 6, "2002" } };
    CHECK(near(where(s5, 6), 0));
    // Every fixed one where it should be, in any order
    vector<Src> all = { { 11, "506314" }, { 12, "506311" }, { 13, "506313" }, { 14, "506310" },
                        { 15, "506315" }, { 16, "506312" } };
    const double want[] = { 0.25, 1, 0.5, -1, 0, -0.5 };
    for (unsigned i = 0; i < all.size(); i++) {
        double p = where(all, all[i].id);
        cout << "fixed: " << all[i].name << " at " << p << endl;
        CHECK(near(p, want[i]));
    }
}

int main(int, const char**) {
    testLimiter();
    testFixedPositions();
    testPan();
    testMixer();
    testEncoder();
    testConfig();
    cout << "All stream tests passed" << endl;
    return 0;
}
