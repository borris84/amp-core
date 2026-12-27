/**
 * Copyright (C) 2025, Bruce MacKinnon KC1FSZ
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
// The audio tick lined up with a sound card: how long each block waits for its tick, and
// how many come too late for it, with cards at any point of the tick, with clocks that are 
// not the same, and with a program that is busy now and then.
#include <cmath>
#include <cstdio>
#include <random>

#include "amp/TickAligner.h"

using namespace kc1fsz::amp;

static int failures = 0;

static void run(const char* name, double offsetUs, double ppm, double jitterUs, double stallEveryS,
    double maxAvgMs, unsigned maxLate) {
    std::mt19937 rng(1);
    std::uniform_real_distribution<double> u(0, 1);
    TickAligner a;
    const double T = TickAligner::TICK_US;
    double waitSum = 0, plainSum = 0, stallUntil = 0, nextStall = stallEveryS * 1e6;
    unsigned n = 0, late = 0;
    int32_t lastPhase = 0;
    unsigned jumps = 0, inAudio = 0;
    int32_t before = 0;
    bool wasIdle = true;
    for (unsigned i = 0; i < 90000; i++) {   // 30 minutes
        const double true_ = 1e9 + offsetUs + i * T * (1 + ppm / 1e6);
        double done = true_ + u(rng) * jitterUs;
        if (stallEveryS > 0 && true_ - 1e9 > nextStall) {
            stallUntil = true_ + 50000;
            nextStall += stallEveryS * 1e6;
        }
        const bool stalled = done < stallUntil;
        if (stalled) done = stallUntil;
        const int32_t phase = a.getPhaseUs();
        if (i > 100) {
            if (std::abs(phase - lastPhase) > 1000) jumps++;
            // the first tick from 2 ms before it should be done
            const double tick = std::ceil((true_ - 2000 - phase) / T) * T + phase;
            if (!stalled) {
                if (done > tick) late++;
                else waitSum += tick - done;
                plainSum += std::ceil(done / T) * T - done;
                n++;
            }
        }
        lastPhase = phase;
        const bool idle = i % 3000 < 100;    // talks for 58 s of each minute
        if (std::abs(phase - before) > 1000 && !wasIdle) inAudio++;
        before = phase;
        a.add((uint64_t)done, idle);
        wasIdle = idle;
    }
    const double avg = waitSum / n / 1000;
    const bool ok = avg <= maxAvgMs && late <= maxLate && inAudio == 0;
    printf("%s %-34s waits %.2f ms (%.2f before), %u of %u late, %u whole ticks moved (%u in audio)\n", 
        ok ? "ok  " : "FAIL", name, avg, plainSum / n / 1000, late, n, jumps, inAudio);
    if (!ok) failures++;
}

int main(int, const char**) {
    for (int o = 0; o < 20000; o += 2500) {
        char name[40];
        snprintf(name, sizeof(name), "%.1f ms after the tick", o / 1000.0);
        run(name, o, 0, 300, 0, 1.0, 0);
    }
    run("card 100 ppm slow", 3000, 100, 300, 0, 1.0, 0);
    run("card 100 ppm fast", 3000, -100, 300, 0, 1.0, 0);
    run("1 ms steps", 7000, 30, 1000, 0, 1.5, 0);
    run("5 ms steps (the longest period)", 7000, 30, 4900, 0, 5.5, 900);
    run("busy for 50 ms every 20 s", 7000, 30, 300, 20, 1.0, 0);
    printf(failures ? "%d FAILED\n" : "all ok\n", failures);
    return failures ? 1 : 0;
}
