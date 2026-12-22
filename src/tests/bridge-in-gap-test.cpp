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
 * Nothing of one transmission is heard at the start of the next: a loud
 * transmission that stops (with or without an unkey), a pause, then one that is
 * all zeros. What comes out for the second must be all zeros too (the loss
 * concealment and the resampler keep a few ms of what came before).
 *
 * And a pause in a transmission (nothing but zeros, ex: from a noise gate) comes
 * out like the rest of it, but a station that only sends silence isn't heard.
 */
#include <cmath>
#include <cstring>
#include <functional>
#include <iostream>
#include <vector>

#include <kc1fsz-tools/linux/MTLog.h>

#include "TestClock.h"
#include "BridgeIn.h"
#include "BridgeOut.h"
#include "Message.h"
#include "IAX2Util.h"
#include "Transcoder_G711_ULAW.h"
#include "Transcoder_SLIN_8K.h"
#include "Transcoder_SLIN_16K.h"
#include "Transcoder_SLIN_48K.h"
#include "Transcoder_G722.h"

using namespace std;
using namespace kc1fsz;
using namespace kc1fsz::amp;

#define CHECK(cond) do { if (!(cond)) { \
    cout << "FAILED line " << __LINE__ << ": " #cond << endl; exit(1); } } while (0)

struct Out { uint32_t ms; int peak; };

// Encodes a 20 ms block for the CODEC
// (start: the sender's first block of a transmission. A G.722 sender that has
// fixed the same thing starts its encoder afresh.)
static unsigned encode(CODECType codec, const int16_t* pcm, uint8_t* out, bool start) {
    static Transcoder_G711_ULAW ulaw;
    static Transcoder_SLIN_8K s8;
    static Transcoder_SLIN_16K s16;
    static Transcoder_G722 g722;
    if (start)
        g722.reset();
    const unsigned n = codecBlockSize(codec);
    switch (codec) {
        case CODECType::IAX2_CODEC_G711_ULAW: ulaw.encode(pcm, n, out, n); return n;
        case CODECType::IAX2_CODEC_SLIN_8K: s8.encode(pcm, n, out, n * 2); return n * 2;
        case CODECType::IAX2_CODEC_SLIN_16K: s16.encode(pcm, n, out, n * 2); return n * 2;
        case CODECType::IAX2_CODEC_G722: g722.encode(pcm, n, out, n / 2); return n / 2;
        default: return 0;
    }
}

// Returns the peak of the second transmission's output and how many of its blocks
// had anything in them
static int run(CODECType codec, bool unkey, const char* name) {
    MTLog log;
    TestClock clock;
    BridgeIn in;
    in.init(&log, &log, &clock);
    in.setCodec(codec);
    in.setJitterBufferInitialMargin(40);
    in.setStartTime(0);
    in.setDropSilentFrames(false);
    vector<Out> outs;
    in.setSink([&](const Message& m) {
        const int16_t* s = (const int16_t*)m.body();
        int peak = 0;
        for (unsigned i = 0; i < m.size() / 2; i++)
            peak = max(peak, abs((int)s[i]));
        outs.push_back({ clock.time(), peak });
    });

    const unsigned n = codecBlockSize(codec);
    const unsigned rate = codecSampleRate(codec);
    int16_t pcm[960];
    uint8_t enc[1024];
    // The first: 1 s of a 1 kHz tone at -6 dBFS, then it just stops. The second
    // starts 3 s later: 1 s of zeros.
    const uint32_t T2 = 4000;
    for (uint32_t t = 0; t < 5200; t += 20) {
        clock.setTime(t);
        bool send = false;
        if (t < 1000) {
            for (unsigned i = 0; i < n; i++) {
                double ph = 2 * M_PI * 1000.0 * ((double)(t / 20) * n + i) / rate;
                pcm[i] = (int16_t)(16384 * sin(ph));
            }
            send = true;
        }
        else if (t >= T2 && t < T2 + 1000) {
            memset(pcm, 0, sizeof(pcm));
            send = true;
        }
        if (send) {
            unsigned len = encode(codec, pcm, enc, t == 0 || t == T2);
            MessageWrapper m(Message::Type::AUDIO, codec, len, enc, t, t);
            in.consume(m);
        }
        if (unkey && t == 1000) {
            MessageEmpty m = MessageEmpty::signal(Message::SignalType::RADIO_UNKEY);
            in.consume(m);
        }
        in.audioRateTick(t);
    }
    int peak = 0, loud = 0;
    for (const Out& o : outs)
        if (o.ms >= T2) {
            peak = max(peak, o.peak);
            if (o.peak > 0) loud++;
        }
    cout << name << (unkey ? " (unkey)   " : " (no unkey)") << ": the silent transmission's peak "
         << peak << " (" << (peak ? (int)(20 * log10(peak / 32767.0)) : -999) << " dBFS), in "
         << loud << " blocks" << endl;
    return peak;
}

// Sends slin48 by the frame: plan(t) is 's' (sound), 'z' (zeros), '-' (nothing), 
// 'u' (an unkey, nothing else) or 'U' (an unkey and then a frame of zeros). Returns 
// when blocks came out.
static vector<Out> runPlan(uint32_t endMs, function<char(uint32_t)> plan, 
    function<void(BridgeIn&, uint32_t)> also = nullptr) {
    MTLog log;
    TestClock clock;
    BridgeIn in;
    in.init(&log, &log, &clock);
    in.setCodec(CODECType::IAX2_CODEC_SLIN_48K);
    in.setJitterBufferInitialMargin(40);
    in.setStartTime(0);
    vector<Out> outs;
    in.setSink([&](const Message& m) {
        const int16_t* s = (const int16_t*)m.body();
        int peak = 0;
        for (unsigned i = 0; i < m.size() / 2; i++)
            peak = max(peak, abs((int)s[i]));
        outs.push_back({ clock.time(), peak });
    });
    Transcoder_SLIN_48K s48;
    for (uint32_t t = 1000; t < endMs; t += 20) {
        clock.setTime(t);
        if (also)
            also(in, t);
        const char c = plan(t);
        if (c == 'u' || c == 'U') {
            MessageEmpty m = MessageEmpty::signal(Message::SignalType::RADIO_UNKEY);
            in.consume(m);
        }
        if (c == 's' || c == 'z' || c == 'U') {
            int16_t pcm[960] = { 0 };
            uint8_t enc[1920];
            if (c == 's')
                for (unsigned i = 0; i < 960; i++)
                    pcm[i] = (int16_t)(8000 * sin(2 * M_PI * 1000.0 * i / 48000));
            s48.encode(pcm, 960, enc, sizeof(enc));
            MessageWrapper m(Message::Type::AUDIO, CODECType::IAX2_CODEC_SLIN_48K, sizeof(enc), enc, t, t);
            in.consume(m);
        }
        in.audioRateTick(t);
    }
    return outs;
}

// The longest time with nothing out in [from, to)
static uint32_t longestGap(const vector<Out>& outs, uint32_t from, uint32_t to) {
    uint32_t last = from, gap = 0;
    for (const Out& o : outs)
        if (o.ms >= from && o.ms < to) {
            gap = max(gap, o.ms - last);
            last = o.ms;
        }
    return max(gap, to - last);
}

static uint32_t lastOut(const vector<Out>& outs) { return outs.empty() ? 0 : outs.back().ms; }

static void pauses() {
    // Sound, a 3 s pause, sound, unkey: all of it comes out, and it ends on time
    auto o = runPlan(9000, [](uint32_t t) { 
        return t < 2000 ? 's' : t < 5000 ? 'z' : t < 6000 ? 's' : t == 6000 ? 'u' : '-'; });
    cout << "a pause: longest gap " << longestGap(o, 1100, 6000) << " ms, the end at " << lastOut(o) << endl;
    CHECK(longestGap(o, 1100, 6000) <= 20);
    CHECK(lastOut(o) >= 6000 && lastOut(o) <= 6100);
    // With a lost frame in the pause
    o = runPlan(9000, [](uint32_t t) { 
        return t < 2000 ? 's' : t == 3000 ? '-' : t < 5000 ? 'z' : t < 6000 ? 's' : t == 6000 ? 'u' : '-'; });
    CHECK(longestGap(o, 1100, 6000) <= 20);
    // Nothing but silence: not heard
    o = runPlan(9000, [](uint32_t) { return 'z'; });
    CHECK(o.empty());
    // Never unkeys, and goes on sending silence: 5 s of it, then sound is heard again
    o = runPlan(20000, [](uint32_t t) { return t < 2000 ? 's' : t < 15000 ? 'z' : 's'; });
    cout << "no unkey: longest gap " << longestGap(o, 1100, 20000) << " ms" << endl;
    CHECK(longestGap(o, 1100, 7000) <= 20);
    CHECK(longestGap(o, 7200, 15000) == 15000 - 7200);
    CHECK(longestGap(o, 15100, 20000) <= 20);
    // Has unkeyed before: a pause longer than 5 s is kept
    o = runPlan(20000, [](uint32_t t) { 
        return t < 2000 ? 's' : t == 2000 ? 'u' : t < 4000 ? '-' : t < 5000 ? 's' : t < 17000 ? 'z' : 
            t == 17000 ? 'u' : '-'; });
    CHECK(longestGap(o, 4100, 17000) <= 20);
    CHECK(lastOut(o) <= 17100);
    // ... but not forever
    o = runPlan(260000, [](uint32_t t) { 
        return t < 2000 ? 's' : t == 2000 ? 'u' : t < 4000 ? '-' : t < 5000 ? 's' : 'z'; });
    cout << "stuck: silence ends at " << lastOut(o) << endl;
    CHECK(lastOut(o) > 184000 && lastOut(o) < 186000);
    // Unkeys, and silence goes straight on: over at the unkey
    o = runPlan(9000, [](uint32_t t) { return t < 2000 ? 's' : t == 2000 ? 'U' : 'z'; });
    cout << "silence after the unkey: the end at " << lastOut(o) << endl;
    CHECK(lastOut(o) >= 1980 && lastOut(o) <= 2100);
    // Stops in a pause with no unkey: no long tail of made up silence
    o = runPlan(9000, [](uint32_t t) { return t < 2000 ? 's' : t < 3000 ? 'z' : '-'; });
    cout << "stopped with no unkey: the end at " << lastOut(o) << endl;
    CHECK(lastOut(o) >= 2980 && lastOut(o) <= 3160);
}

// A filter (ex: noise reduction) comes and goes between transmissions, not in one, and 
// starts over with each
static void filter() {
    struct Half : public kc1fsz::amp::AudioFilter {
        Half(int& r) : resets(r) { }
        void reset() override { resets++; }
        void process(int16_t* p, unsigned n) override { for (unsigned i = 0; i < n; i++) p[i] /= 2; }
        int& resets;
    };
    int made = 0, resets = 0;
    const BridgeIn::FilterFactory make = [&]() { made++; return make_unique<Half>(resets); };
    // On at 1.5 s and off at 7.5 s, each in the middle of a transmission
    auto o = runPlan(11000, [](uint32_t t) { return (t / 1000) % 2 ? 's' : t % 1000 == 0 ? 'u' : '-'; }, 
        [&](BridgeIn& in, uint32_t t) { 
            if (t == 1500) in.setFilter(&make);
            if (t == 7500) in.setFilter(nullptr); });
    auto peak = [&](uint32_t from) {
        int p = 0;
        for (const Out& x : o) if (x.ms >= from && x.ms < from + 800) p = max(p, x.peak);
        return p;
    };
    CHECK(abs(peak(1100) - 8000) < 100);
    CHECK(abs(peak(3100) - 4000) < 100);
    CHECK(abs(peak(5100) - 4000) < 100);
    CHECK(abs(peak(7100) - 4000) < 100);
    CHECK(abs(peak(9100) - 8000) < 100);
    CHECK(made == 1);
    CHECK(resets >= 2);
    cout << "a filter comes and goes between transmissions" << endl;
}

// Opus from a BridgeOut to a BridgeIn: sound that stops, a pause, and then silence
static int opusBothWays() {
    MTLog log;
    TestClock clock;
    BridgeOut out;
    out.init(&log, &clock);
    out.setCodec(CODECType::IAX2_CODEC_OPUS);
    BridgeIn in;
    in.init(&log, &log, &clock);
    in.setCodec(CODECType::IAX2_CODEC_OPUS);
    in.setJitterBufferInitialMargin(40);
    in.setStartTime(0);
    in.setDropSilentFrames(false);
    int first = 0, second = 0;
    out.setSink([&](const Message& m) { in.consume(m); });
    in.setSink([&](const Message& m) {
        const int16_t* s = (const int16_t*)m.body();
        int& peak = clock.time() < 11500 ? first : second;
        for (unsigned i = 0; i < m.size() / 2; i++)
            peak = max(peak, abs((int)s[i]));
    });
    // (a clock that starts at 0 looks like nothing was ever sent)
    for (uint32_t t = 10000; t < 13000; t += 20) {
        clock.setTime(t);
        if (t < 11000 || t >= 12000) {
            int16_t pcm[960] = { 0 };
            if (t < 11000)
                for (unsigned i = 0; i < 960; i++)
                    pcm[i] = (int16_t)(16384 * sin(2 * M_PI * 1010.0 * (t * 48 + i) / 48000));
            MessageWrapper m(Message::Type::AUDIO, CODECType::IAX2_CODEC_PCM_48K, sizeof(pcm), 
                (const uint8_t*)pcm, t, t);
            out.consume(m);
        }
        in.audioRateTick(t);
    }
    cout << "opus, sent and received: peak " << first << ", and of the silent transmission after it " << second << endl;
    CHECK(first > 14000 && first < 18000);
    return second;
}

int main(int, const char**) {
    pauses();
    filter();
    int bad = 0;
    for (CODECType c : { CODECType::IAX2_CODEC_G711_ULAW, CODECType::IAX2_CODEC_SLIN_8K,
                         CODECType::IAX2_CODEC_SLIN_16K, CODECType::IAX2_CODEC_G722 })
        for (bool unkey : { false, true }) {
            const char* name = c == CODECType::IAX2_CODEC_G711_ULAW ? "ulaw   " :
                c == CODECType::IAX2_CODEC_SLIN_8K ? "slin8  " :
                c == CODECType::IAX2_CODEC_SLIN_16K ? "slin16 " : "g722   ";
            // (G.722 decodes silence to a few least significant bits: -78 dBFS)
            const int allowed = c == CODECType::IAX2_CODEC_G722 ? 8 : 0;
            if (run(c, unkey, name) > allowed)
                bad++;
        }
    // (a few least significant bits, as G.722)
    CHECK(opusBothWays() <= 8);
    CHECK(bad == 0);
    cout << "ok" << endl;
    return 0;
}
