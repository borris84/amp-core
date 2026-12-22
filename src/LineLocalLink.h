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
#pragma once

#include <cstdint>
#include <string>

#include "Line.h"

namespace kc1fsz {

class Log;
class Clock;
class MessageConsumer;

    namespace amp {

/**
 * A link between two nodes (Bridges) in the same program, with no network in
 * between: each Bridge has a call to the other node, and what one sends to
 * its call the other gets from its call (48K linear, no jitter buffer). It is
 * always up: dropped from either end, it comes back a few seconds later.
 * (amp-server uses it to join EchoLink's own node to the radio's.)
 */
class LineLocalLink : public Line {
public:

    LineLocalLink(Log& log, Clock& clock, unsigned busId, MessageConsumer& bus,
        unsigned lineA, const std::string& nodeA, unsigned lineB, const std::string& nodeB);

    void start();

    void consume(const Message& msg) override;
    void oneSecTick() override;

private:

    // The call in A's Bridge (to node B) is callId 1, the one in B's is 2
    void _startCall(unsigned callId);
    void _endCalls(const char* why);

    Log& _log;
    Clock& _clock;
    const unsigned _busId;
    MessageConsumer& _bus;
    const unsigned _lineA, _lineB;
    const std::string _nodeA, _nodeB;
    bool _up = false;
    bool _started = false;
    uint64_t _downAtMs = 0;
    uint32_t _startTime = 0;
};

    }
}
