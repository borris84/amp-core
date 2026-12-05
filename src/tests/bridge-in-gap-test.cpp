/**
 * Copyright (C) 2026, Ampersand project contributors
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
 */
#include <cmath>
#include <cstring>
#include <iostream>
#include <vector>

#include <kc1fsz-tools/linux/MTLog.h>

#include "TestClock.h"
#include "BridgeIn.h"
#include "Message.h"
#include "IAX2Util.h"
#include "Transcoder_G711_ULAW.h"
#include "Transcoder_SLIN_8K.h"
#include "Transcoder_SLIN_16K.h"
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

int main(int, const char**) {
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
    CHECK(bad == 0);
    cout << "ok" << endl;
    return 0;
}
