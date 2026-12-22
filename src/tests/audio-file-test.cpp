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
 * Tests for loadAudioFile48K()/decodeAudioFile48K().
 */
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

#include "itu-g711-codec/codec.h"
#include "amp/Ampersand.h"
#include "AudioFile.h"

using namespace std;
using namespace kc1fsz;

static void put16(vector<uint8_t>& v, uint16_t x) { v.push_back(x & 0xff); v.push_back(x >> 8); }
static void put32(vector<uint8_t>& v, uint32_t x) { put16(v, x & 0xffff); put16(v, x >> 16); }
static void putTag(vector<uint8_t>& v, const char* t) { v.insert(v.end(), t, t + 4); }

// A -12 dBFS tone
static int16_t tone(double hz, unsigned rate, size_t i) {
    return (int16_t)(0.25 * 32767.0 * sin(2.0 * M_PI * hz * i / rate));
}

static vector<uint8_t> makeWav(unsigned rate, unsigned channels, bool ulaw,
    double seconds, bool extraChunk = false) {
    const size_t samples = (size_t)(rate * seconds);
    vector<uint8_t> body;
    for (size_t i = 0; i < samples; i++)
        for (unsigned c = 0; c < channels; c++) {
            int16_t s = tone(1000, rate, i);
            if (ulaw) body.push_back(encode_ulaw(s));
            else put16(body, (uint16_t)s);
        }
    const unsigned bits = ulaw ? 8 : 16;
    vector<uint8_t> w;
    putTag(w, "RIFF"); put32(w, 0); putTag(w, "WAVE");
    putTag(w, "fmt "); put32(w, 16);
    put16(w, ulaw ? 7 : 1); put16(w, channels); put32(w, rate);
    put32(w, rate * channels * bits / 8); put16(w, channels * bits / 8); put16(w, bits);
    if (extraChunk) {
        // An odd-length chunk that has to be skipped (with its pad byte)
        putTag(w, "LIST"); put32(w, 3); w.push_back('a'); w.push_back('b'); w.push_back('c'); w.push_back(0);
    }
    putTag(w, "data"); put32(w, body.size());
    w.insert(w.end(), body.begin(), body.end());
    uint32_t riffLen = w.size() - 8;
    memcpy(w.data() + 4, &riffLen, 4);
    return w;
}

static double levelDb(const vector<PCM16Frame>& frames, unsigned frameIx, double hz) {
    const PCM16Frame& f = frames.at(frameIx);
    const double w = 2.0 * M_PI * hz / 48000.0, c = 2.0 * cos(w);
    double s1 = 0, s2 = 0;
    const unsigned n = f.size();
    for (unsigned i = 0; i < n; i++) {
        double win = 0.5 - 0.5 * cos(2.0 * M_PI * i / (n - 1));
        double s0 = f.data()[i] * win + c * s1 - s2;
        s2 = s1; s1 = s0;
    }
    double re = s1 - s2 * cos(w), im = s2 * sin(w);
    return 20.0 * log10(2.0 * sqrt(re * re + im * im) / (n * 0.5) / 32767.0 + 1e-9);
}

static void check(const char* name, const vector<uint8_t>& data, unsigned expectFrames,
    double expectDb = -12.0) {
    vector<PCM16Frame> frames;
    string err;
    bool ok = amp::decodeAudioFile48K(name, data.data(), data.size(), frames, err);
    if (!ok)
        cout << name << ": " << err << endl;
    assert(ok);
    assert(frames.size() == expectFrames);
    for (const auto& f : frames)
        assert(f.size() == BLOCK_SIZE_48K);
    // Middle of the file, away from the resampler's start-up
    double db = levelDb(frames, frames.size() / 2, 1000);
    cout << name << ": " << frames.size() << " frames, 1 kHz " << db << " dBFS" << endl;
    assert(fabs(db - expectDb) < 1.0);
}

static void expectFail(const char* name, const vector<uint8_t>& data, const char* why) {
    vector<PCM16Frame> frames;
    string err;
    assert(!amp::decodeAudioFile48K(name, data.data(), data.size(), frames, err));
    cout << "Rejected (" << why << "): " << err << endl;
    assert(!err.empty());
}

int main(int, const char**) {

    // WAV, 1 second = 50 frames at any rate
    check("a.wav", makeWav(8000, 1, false, 1.0), 50);
    check("b.WAV", makeWav(16000, 1, false, 1.0), 50);
    check("c.wav", makeWav(48000, 1, false, 1.0), 50);
    check("stereo.wav", makeWav(16000, 2, false, 1.0), 50);
    check("ulaw.wav", makeWav(8000, 1, true, 1.0), 50);
    check("chunks.wav", makeWav(8000, 1, false, 1.0, true), 50);
    // A partial last frame is padded: 1.01s = 51 frames
    check("partial.wav", makeWav(8000, 1, false, 1.01), 51);

    // WAV at other rates is resampled
    check("d.wav", makeWav(22050, 1, false, 1.0), 50);
    check("e.wav", makeWav(44100, 2, false, 1.0), 50);
    check("f.wav", makeWav(11025, 1, false, 1.0), 50);
    check("g.wav", makeWav(32000, 1, false, 1.0), 50);
    check("h.wav", makeWav(96000, 1, false, 1.0), 50);
    check("i.wav", makeWav(12345, 1, false, 1.0), 50);

    // Other WAV encodings: 8-bit, 24-bit, 32-bit float, A-law
    {
        auto other = [](unsigned format, unsigned bits, unsigned rate) {
            vector<uint8_t> body;
            for (size_t i = 0; i < rate; i++) {
                double x = 0.25 * sin(2.0 * M_PI * 1000 * i / rate);
                if (format == 1 && bits == 8) body.push_back((uint8_t)lrint(128 + 127 * x));
                else if (format == 1 && bits == 24) {
                    int32_t v = (int32_t)lrint(x * 8388607);
                    body.push_back(v & 0xff); body.push_back((v >> 8) & 0xff); body.push_back((v >> 16) & 0xff);
                }
                else if (format == 3) { float f = (float)x; uint32_t u; memcpy(&u, &f, 4); put32(body, u); }
                else if (format == 6) {
                    // A-law by search (there's no encoder here)
                    int16_t want = (int16_t)lrint(x * 32767); int best = 0, bestErr = 1 << 30;
                    for (int c = 0; c < 256; c++) {
                        uint8_t a = c ^ 0x55; int t = (a & 0x0f) << 4; int seg = (a & 0x70) >> 4;
                        if (seg == 0) t += 8; else if (seg == 1) t += 0x108; else { t += 0x108; t <<= seg - 1; }
                        int v = (a & 0x80) ? t : -t;
                        if (abs(v - want) < bestErr) { bestErr = abs(v - want); best = c; }
                    }
                    body.push_back((uint8_t)best);
                }
            }
            vector<uint8_t> w;
            putTag(w, "RIFF"); put32(w, 0); putTag(w, "WAVE");
            putTag(w, "fmt "); put32(w, 16);
            put16(w, format); put16(w, 1); put32(w, rate);
            put32(w, rate * bits / 8); put16(w, bits / 8); put16(w, bits);
            putTag(w, "data"); put32(w, body.size());
            w.insert(w.end(), body.begin(), body.end());
            return w;
        };
        check("u8.wav", other(1, 8, 8000), 50);
        check("s24.wav", other(1, 24, 48000), 50);
        check("f32.wav", other(3, 32, 44100), 50);
        check("alaw.wav", other(6, 8, 8000), 50);
    }

    // Nothing folds back from above 24 kHz: a 30 kHz tone at 96K would 
    // land at 18 kHz
    {
        vector<uint8_t> body;
        for (size_t i = 0; i < 96000; i++) put16(body, (uint16_t)tone(30000, 96000, i));
        vector<PCM16Frame> frames;
        string err;
        assert(amp::decodeAudioFile48K("hi.sln96", body.data(), body.size(), frames, err));
        double db = levelDb(frames, 25, 18000);
        cout << "30 kHz at 96K, at 18 kHz after: " << db << " dBFS" << endl;
        assert(db < -80);
    }
    // No images going up: 1 kHz at 8K would have an image at 7 kHz
    {
        vector<uint8_t> body;
        for (size_t i = 0; i < 8000; i++) put16(body, (uint16_t)tone(1000, 8000, i));
        vector<PCM16Frame> frames;
        string err;
        assert(amp::decodeAudioFile48K("lo.sln", body.data(), body.size(), frames, err));
        double db7 = levelDb(frames, 25, 7000), db9 = levelDb(frames, 25, 9000);
        cout << "1 kHz at 8K, images at 7 and 9 kHz: " << db7 << ", " << db9 << " dBFS" << endl;
        assert(db7 < -70 && db9 < -70);
    }
    // Flat to near the top: 3.5 kHz at 8K and 19.5 kHz at 44.1K
    {
        vector<uint8_t> a, b;
        for (size_t i = 0; i < 8000; i++) put16(a, (uint16_t)tone(3500, 8000, i));
        for (size_t i = 0; i < 44100; i++) put16(b, (uint16_t)tone(19500, 44100, i));
        vector<PCM16Frame> fa, fb;
        string err;
        assert(amp::decodeAudioFile48K("a.sln", a.data(), a.size(), fa, err));
        assert(amp::decodeAudioFile48K("b.sln44", b.data(), b.size(), fb, err));
        double da = levelDb(fa, 25, 3500), dbb = levelDb(fb, 25, 19500);
        cout << "3.5 kHz at 8K: " << da << " dBFS, 19.5 kHz at 44.1K: " << dbb << " dBFS" << endl;
        assert(fabs(da + 12) < 0.5 && fabs(dbb + 12) < 0.5);
    }

    // Asterisk raw formats
    {
        vector<uint8_t> ul, sln, sln16, sln48;
        for (size_t i = 0; i < 8000; i++) {
            ul.push_back(encode_ulaw(tone(1000, 8000, i)));
            put16(sln, (uint16_t)tone(1000, 8000, i));
        }
        for (size_t i = 0; i < 16000; i++) put16(sln16, (uint16_t)tone(1000, 16000, i));
        for (size_t i = 0; i < 48000; i++) put16(sln48, (uint16_t)tone(1000, 48000, i));
        check("node.ulaw", ul, 50);
        check("node.ul", ul, 50);
        check("node.sln", sln, 50);
        check("node.raw", sln, 50);
        check("node.sln16", sln16, 50);
        check("node.sln48", sln48, 50);
        check("node.slin16", sln16, 50);
        check("node.pcm", ul, 50);
    }

    // Truncation is a warning, not a failure
    {
        vector<uint8_t> w = makeWav(8000, 1, false, 3.0);
        vector<PCM16Frame> frames;
        string err;
        assert(amp::decodeAudioFile48K("long.wav", w.data(), w.size(), frames, err, 2));
        assert(frames.size() == 100);
        assert(!err.empty());
    }

    // Problems
    expectFail("x.gsm", vector<uint8_t>(100, 0), "type");
    expectFail("x.wav", vector<uint8_t>(100, 0), "not RIFF");
    expectFail("x.wav", makeWav(500, 1, false, 0.5), "rate");
    expectFail("x.ulaw", vector<uint8_t>(), "empty");
    {
        vector<uint8_t> w = makeWav(8000, 1, false, 0.5);
        // ADPCM is not supported
        w[20] = 2;
        expectFail("x.wav", w, "ADPCM");
    }
    {
        // Data chunk length beyond the end of the file is tolerated
        vector<uint8_t> w = makeWav(8000, 1, false, 1.0);
        uint32_t big = 0x7fffffff;
        memcpy(w.data() + 40, &big, 4);
        vector<PCM16Frame> frames;
        string err;
        assert(amp::decodeAudioFile48K("big.wav", w.data(), w.size(), frames, err));
        assert(frames.size() == 50);
    }

    // From disk
    {
        const char* path = "/tmp/amp-audio-file-test.wav";
        vector<uint8_t> w = makeWav(16000, 1, false, 0.5);
        FILE* f = fopen(path, "wb");
        assert(f);
        fwrite(w.data(), 1, w.size(), f);
        fclose(f);
        vector<PCM16Frame> frames;
        string err;
        assert(amp::loadAudioFile48K(path, frames, err));
        assert(frames.size() == 25);
        remove(path);
        assert(!amp::loadAudioFile48K(path, frames, err));
        cout << "Missing file: " << err << endl;
    }

    cout << "All audio file tests passed" << endl;
    return 0;
}
