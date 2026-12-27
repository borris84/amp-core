/**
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
// The adaptive jitter buffer against the fixed one, on simulated networks: how long the 
// audio waits, and how much of it is lost. Also the network that changes in the middle of a 
// transmission, clocks that drift, and timestamps that start again.
#include <cassert>
#include <cmath>
#include <cstdio>
#include <functional>
#include <random>
#include <vector>

#include "kc1fsz-tools/Log.h"
#include "amp/SequencingBufferStd.h"

using namespace std;
using namespace kc1fsz;
using namespace kc1fsz::amp;

struct Frame {
    uint32_t orig = 0, rx = 0;
    uint32_t getOrigMs() const { return orig; }
    uint32_t getRxMs() const { return rx; }
};

class QuietLog : public Log {
public:
    void info(const char*, ...) { }
    void error(const char*, ...) { }
};

struct Net {
    const char* name;
    // The extra time on the way (ms) of the frame sent at t (ms); negative: lost
    function<double(double t, mt19937& g)> delay;
    // How much faster the sender's clock is
    double drift = 0;
    // A pause between transmissions
    double pauseMs = 3000;
    // Added to the timestamps at the start of each transmission
    int restamp = 0;
    int transmissions = 20;
    double talkMs = 15000;
};

struct Result { double waitMs = 0, waitLaterMs = 0, lost = 0, lostLater = 0; unsigned maxGapMs = 0; };

// (waits are after the fastest possible way through this network, so they include jitter)
static Result run(const Net& net, unsigned minMs, unsigned maxMs, unsigned seed) {
    mt19937 g(seed);
    struct Sent { Frame f; double sentMs; int tx; };
    vector<Sent> sent;
    double t = 5000;
    double stamp = 1000;
    for (int x = 0; x < net.transmissions; x++) {
        stamp += net.restamp * ((x % 2) ? 1 : -1);
        for (double e = t + net.talkMs; t < e; t += 20, stamp += 20 * (1 + net.drift)) {
            const double d = net.delay(t, g);
            if (d >= 0)
                sent.push_back({ { (uint32_t)(int32_t)(lround(stamp / 20) * 20), (uint32_t)(t + 40 + d) }, t, x });
        }
        t += net.pauseMs;
        stamp += net.pauseMs * (1 + net.drift);
    }
    const unsigned total = sent.size();
    // Which frame it was (timestamps can come again when they start again)
    vector<Sent> arr = sent;
    stable_sort(arr.begin(), arr.end(), [](auto& a, auto& b) { return a.f.rx < b.f.rx; });

    QuietLog log;
    SequencingBufferStd<Frame> jb;
    if (minMs < maxMs)
        jb.setAdaptiveMargin(minMs, maxMs);
    else
        jb.setInitialMargin(maxMs);

    Result r;
    double sum = 0, sumLater = 0;
    unsigned played = 0, playedLater = 0, totalLater = 0;
    for (auto& s : sent)
        if (s.tx >= net.transmissions / 2)
            totalLater++;
    size_t next = 0;
    double lastPlay = 0;
    // (the ticks aren't in step with the frames, and are up to 2 ms late)
    for (double now = 5007; now < t + 2000; now += 20) {
        const uint32_t tick = (uint32_t)(now + (g() % 3));
        while (next < arr.size() && arr[next].f.rx <= tick)
            jb.consume(log, arr[next++].f);
        jb.playOut(log, tick, 
            [&](const Frame& f, uint32_t local) {
                // (the frame that was sent with this timestamp and arrived then)
                const Sent* s = nullptr;
                for (size_t i = next; i-- > 0 && !s;)
                    if (arr[i].f.orig == f.orig && arr[i].f.rx == f.rx)
                        s = &arr[i];
                assert(s);
                const double w = local - s->sentMs - 40;
                sum += w; played++;
                if (s->tx >= net.transmissions / 2) { sumLater += w; playedLater++; }
                if (lastPlay && local - lastPlay < net.pauseMs / 2)
                    r.maxGapMs = max(r.maxGapMs, (unsigned)(local - lastPlay));
                lastPlay = local;
            },
            [](uint32_t, uint32_t, uint32_t) { });
    }
    r.waitMs = sum / played;
    r.waitLaterMs = sumLater / playedLater;
    r.lost = 100.0 * (total - played) / total;
    r.lostLater = 100.0 * (totalLater - playedLater) / totalLater;
    return r;
}

int main() {
    auto expo = [](double mean) { return [mean](double, mt19937& g) { return exponential_distribution<double>(1 / mean)(g); }; };
    auto stalls = [](double everyMs, double len, double jitter) {
        // The network stands still for len ms every so often, then everything comes at once
        return [=](double t, mt19937& g) { 
            const double in = fmod(t, everyMs);
            return max(in < len ? len - in : 0, uniform_real_distribution<double>(0, jitter)(g)); };
    };
    vector<Net> nets = {
        { "clean", [](double, mt19937& g) { return uniform_real_distribution<double>(0, 2)(g); } },
        { "good internet (jitter 5)", expo(5) },
        { "jitter 15", expo(15) },
        { "jitter 30 (bad)", expo(30) },
        { "wifi: 60 ms stalls each 2 s", stalls(1990, 60, 8) },
        { "stalls of 120 ms each 3 s", stalls(2990, 120, 8) },
        { "stalls of 400 ms each 20 s", stalls(19990, 400, 8) },
        { "a route 80 ms longer mid-way", [](double t, mt19937& g) { 
            return (fmod(t, 100000) > 50000 ? 80 : 0) + uniform_real_distribution<double>(0, 5)(g); } },
        { "good, then jitter 25, then good", [](double t, mt19937& g) { 
            return exponential_distribution<double>(1 / ((t > 120000 && t < 200000) ? 25.0 : 3.0))(g); } },
        { "3% lost", [](double, mt19937& g) { return g() % 100 < 3 ? -1.0 : uniform_real_distribution<double>(0, 5)(g); } },
        { "clock +200 ppm, 5 min pauses", expo(4), 200e-6, 300000 },
        { "clock -200 ppm, 5 min pauses", expo(4), -200e-6, 300000 },
        { "timestamps jump 500 ms", expo(4), 0, 3000, 500 },
        { "4 frames per packet", [](double t, mt19937&) { return 60 - fmod(t, 80); } },
        { "one hour transmission +100 ppm", expo(4), 100e-6, 3000, 0, 1, 3600000 },
        { "one hour transmission -100 ppm", expo(4), -100e-6, 3000, 0, 1, 3600000 },
    };
    printf("%-34s %21s   %35s\n", "", "fixed 200", "40 to 200 (second half)");
    printf("%-34s %7s %6s %6s   %7s %7s %6s %6s %6s\n", "", "wait", "lost%", "gap", "wait", "wait2", "lost%", "lost2%", "gap");
    bool ok = true;
    for (auto& n : nets) {
        const Result f = run(n, 200, 200, 1), a = run(n, 40, 200, 1);
        printf("%-34s %7.0f %6.2f %6u   %7.0f %7.0f %6.2f %6.2f %6u", n.name, f.waitMs, f.lost, f.maxGapMs, 
            a.waitMs, a.waitLaterMs, a.lost, a.lostLater, a.maxGapMs);
        // Never slower, and at most 1.5% more lost
        const bool good = a.waitMs <= f.waitMs + 5 && a.lost <= f.lost + 1.5;
        printf("%s\n", good ? "" : "  <-- FAIL");
        ok = ok && good;
    }
    // What the change is for
    const Result c = run(nets[0], 40, 200, 2);
    ok = ok && c.waitLaterMs < 75 && c.lost < 0.1;
    // Fixed when both are the same
    SequencingBufferStd<Frame> jb;
    assert(jb.getMargin() == 100);
    jb.setAdaptiveMargin(40, 200);
    assert(jb.getMargin() == 100);
    jb.setInitialMargin(60);
    assert(jb.getMargin() == 60);
    printf("%s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
