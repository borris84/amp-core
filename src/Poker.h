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
#pragma once

#include <atomic>

#include "kc1fsz-tools/threadsafequeue2.h"
#include "Message.h"

namespace kc1fsz {

class Log;
class Clock;

/**
 * Node diagnostic function.
 */
class Poker {
public:

    struct Request {
        char bindAddr[32] = { 0 };
        char nodeNumber[16] = { 0 };
        unsigned timeoutMs = 250;
        // If set: the node's stats are asked for here too, after the poke
        // (the AllStarLink stats API, the node number goes at the end), so 
        // that the result says what software the node runs
        char statsApiUrl[128] = { 0 };
    };

    struct Result {

        /**
         * The result code
         *  0:  Successful POKE
         * -1:  Node unknown (or DNS failed)
         * -2, -3: A DNS answer that couldn't be read
         * -4, -5, -6: The socket couldn't be made (ex: a bad bind address)
         * -8:  The POKE couldn't be sent
         * -9:  Timeout waiting for PONG response (after all of the attempts)
         * -10: Receive error
         * -11, -12: Something came back, but not a PONG to our POKE
         *
         * isUnreachable() is what says that the node didn't answer; the 
         * others mean that the test couldn't be done.
         */
        int code = 0;

        char addr4[64] = { 0 };
        int port = 0;
        uint32_t pokeTimeMs = 0;

        // From the stats API (Request::statsApiUrl): the node is reporting 
        // to the stats server, and the version that it reports (ex: "3.10.9",
        // "hamvoip-1.7.1-01/22/2022"). Not reporting: empty.
        char appVersion[64] = { 0 };

        /** The node was found and poked, and didn't answer */
        static bool isUnreachable(int code) { 
            return code == -9 || code == -10 || code == -11 || code == -12; 
        }
    };

    /**
     * Sends a POKE message to the designated node and waits for 
     * the corresponding PONG.
     */
    static Result poke(Log& log, Clock& clock, const char* bindAddr,
        const char* nodeNumber, unsigned timeoutMs = 250);
 
    static Result poke(Log& log, Clock& clock, Request req);

    /**
     * A utility function that can be run on an independent thread. 
     * @param runFlag Keep this set to true until it's time to exit the loop.
     */
    static void loop(Log* log, Clock* clock, 
        threadsafequeue2<MessageCarrier>* reqQueue, threadsafequeue2<MessageCarrier>* respQueue,
        std::atomic<bool>* runFlag);
};

}
