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
// The parrot's network test for one node (e2e nettest suite):
//   poker-test <node> [bind address] [timeout ms]
// prints "code <n> time <ms> addr <a> port <p> unreachable <0|1> ms <how long it took>"
// With POKER_STATS_URL set, then what the node reports to the stats server (as the
// parrot asks with its network test), from that URL + the node:
//   "version <version, or -> why <why not, or ->"
#include <cstdlib>
#include <iostream>

#include "kc1fsz-tools/Log.h"
#include "kc1fsz-tools/linux/StdClock.h"

#include "NodeStats.h"
#include "Poker.h"

using namespace std;
using namespace kc1fsz;

int main(int argc, const char** argv) {
    if (argc < 2) {
        cerr << "usage: poker-test <node> [bind address] [timeout ms]" << endl;
        return 2;
    }
    Log log;
    StdClock clock;
    const uint64_t startUs = clock.timeUs();
    Poker::Result r = Poker::poke(log, clock, argc > 2 ? argv[2] : "0.0.0.0", argv[1],
        argc > 3 ? atoi(argv[3]) : 250);
    cout << "code " << r.code << " time " << r.pokeTimeMs << " addr " << r.addr4
         << " port " << r.port << " unreachable " << Poker::Result::isUnreachable(r.code)
         << " ms " << (clock.timeUs() - startUs) / 1000 << endl;
    if (getenv("POKER_STATS_URL") != 0) {
        const NodeStats::Info i = NodeStats::fetch(log, getenv("POKER_STATS_URL"), argv[1], 2500);
        cout << "version " << (i.reporting ? i.version : "-") << " why " 
             << (i.why.empty() ? "-" : i.why) << endl;
    }
    return 0;
}
