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
#include <netinet/in.h>
#include <arpa/nameser.h>
#include <resolv.h>
#include <arpa/inet.h>
#include <netdb.h>

#include <cassert>
#include <cerrno>
#include <cstring>

#include "kc1fsz-tools/Log.h"
#include "kc1fsz-tools/Clock.h"
#include "kc1fsz-tools/MicroDNS.h"
#include "kc1fsz-tools/NetUtils.h"
#include "kc1fsz-tools/raiiholder.h"

#include "IAX2FrameFull.h"
#include "IAX2Util.h"
#include "Message.h"
#include "NodeStats.h"
#include "Poker.h"
#include "ThreadUtil.h"

using namespace std;

namespace kc1fsz {

Poker::Result Poker::poke(Log& log, Clock& clock, Poker::Request req) {
    return poke(log, clock, req.bindAddr, req.nodeNumber, req.timeoutMs);
}

// A DNS query, again once if the resolver says to try again (a timeout or a 
// SERVFAIL, not "no such name"). The answer has to fit in the buffer: 
// res_query() says how long the answer was, which can be more than it kept.
static int dnsQuery(Log& log, const char* name, int type, unsigned char* answer, 
    int answerSize) {
    for (int attempt = 0; attempt < 2; attempt++) {
        int len = res_query(name, ns_c_in, type, answer, answerSize);
        if (len > answerSize) {
            log.info("DNS answer for %s too long (%d)", name, len);
            return -2;
        }
        if (len >= 0)
            return len;
        if (h_errno != TRY_AGAIN)
            break;
        log.info("DNS query for %s failed, trying again", name);
    }
    return -1;
}

Poker::Result Poker::poke(Log& log, Clock& clock, const char* bindAddr,
    const char* nodeNumber, unsigned timeoutMs) {

    // (an SRV answer can have extra records in it: room for all of a UDP answer)
    unsigned char answer[NS_PACKETSZ * 4];
    int answerLen;

    log.info("Test requested for node %s from %s", 
        nodeNumber, bindAddr);

    // Query the SRV record
    char dname[64];
    snprintf(dname, 64, "_iax._udp.%s.nodes.allstarlink.org", nodeNumber);
    answerLen = dnsQuery(log, dname, ns_t_srv, answer, sizeof(answer));
    if (answerLen < 0) 
        return { .code = answerLen };

    uint16_t pri;
    uint16_t weight;
    uint16_t iaxPort;
    char hostname[64];
    int rc2 = microdns::parseDNSAnswer_SRV(answer, answerLen, &pri, &weight, &iaxPort,
        hostname, sizeof(hostname));
    if (rc2 < 0) 
        return { .code = -2 };

    // Resolve the hostname to an IP address
    answerLen = dnsQuery(log, hostname, ns_t_a, answer, sizeof(answer));
    if (answerLen < 0) 
        return { .code = answerLen == -2 ? -3 : -1 };
    uint32_t addr;
    rc2 = microdns::parseDNSAnswer_A(answer, answerLen, &addr);
    if (rc2 < 0)
        return { .code = -3 };

    char dottedAddr[32];
    formatIP4Address(addr, dottedAddr, sizeof(dottedAddr));

    log.info("Testing %s:%d", dottedAddr, iaxPort);

    // Create a UDP socket 
    // The IP address family used for this connection. Either AF_INET
    // or AF_INET6.
    short addrFamily = AF_INET;

    int iaxSockFd = socket(addrFamily, SOCK_DGRAM, 0);
    if (iaxSockFd < 0) {
        log.error("Unable to open IAX port (%d)", errno);
        return { .code = -4 };
    }    
    // Setup a holder so we are sure to close the socket 
    raiiholder<int> fdHolder(&iaxSockFd, [](int* fdp) { ::close(*fdp); });
    
    // Configure reuse
    int optval = 1; 
    // This allows the socket to bind to a port that is in TIME_WAIT state,
    // or allows multiple sockets to bind to the same port (useful for multicast).
    if (setsockopt(iaxSockFd, SOL_SOCKET, SO_REUSEADDR, 
        (const char*)&optval, sizeof(optval)) < 0) {
        log.error("IAX setsockopt SO_REUSEADDR failed (%d)", errno);
        return { .code = -5 };
    }

    // Bind locally
    struct sockaddr_storage servaddr;
    memset(&servaddr, 0, sizeof(servaddr));
    servaddr.ss_family = addrFamily;
    if (addrFamily == AF_INET) {
        // Bind to a specific interface
        ((sockaddr_in&)servaddr).sin_addr.s_addr = inet_addr(bindAddr);
        ((sockaddr_in&)servaddr).sin_port = htons(0);
    }
    else if (addrFamily == AF_INET6) {
        // To bind to all available IPv6 interfaces
        // TODO: Allow this to bec controlled
        ((sockaddr_in6&)servaddr).sin6_addr = in6addr_any; 
        ((sockaddr_in6&)servaddr).sin6_port = htons(0);
    } else {
        assert(false);
    }

    if (::bind(iaxSockFd, (const struct sockaddr*)&servaddr, sizeof(servaddr)) < 0)
        return { .code = -6 };

    sockaddr_storage peerAddr;
    peerAddr.ss_family = addrFamily;
    setIPAddr(peerAddr, dottedAddr);
    setIPPort(peerAddr, iaxPort);
    const sockaddr& peerAddr2 = (const sockaddr&)peerAddr;

    // Up to POKE_ATTEMPTS pokes, each waiting timeoutMs for its PONG, so one 
    // lost packet doesn't make the node unreachable. A PONG to an earlier poke 
    // that comes late still counts (its time is from that poke).
    const unsigned POKE_ATTEMPTS = 3;
    uint32_t originTimes[POKE_ATTEMPTS];
    uint64_t sendTimesUs[POKE_ATTEMPTS];
    int lastError = -9;

    for (unsigned attempt = 0; attempt < POKE_ATTEMPTS; attempt++) {

        // (each poke has its own timestamp, which its PONG has too)
        originTimes[attempt] = clock.time() + attempt;

        // Make a poke message
        IAX2FrameFull poke2;
        poke2.setHeader(
            // Call IDs unused
            0, 0,
            // Timestamp
            originTimes[attempt],
            // SEQ UNUSED
            0, 0, 
            FrameType::IAX2_TYPE_IAX, 
            IAXSubclass::IAX2_SUBCLASS_IAX_POKE);

        sendTimesUs[attempt] = clock.timeUs();
        int rc = ::sendto(iaxSockFd, 
            poke2.buf(), poke2.size(), 
            0, &peerAddr2, getIPAddrSize(peerAddr2));
        if (rc != (int)poke2.size())
            return { .code = -8 };

        // Pull back responses until this poke's time is up
        const uint64_t endUs = sendTimesUs[attempt] + (uint64_t)timeoutMs * 1000;
        while (true) {
            const uint64_t nowUs = clock.timeUs();
            if (nowUs >= endUs)
                break;
            const uint64_t waitUs = endUs - nowUs;
            struct timeval tv;
            tv.tv_sec = waitUs / 1000000;
            tv.tv_usec = waitUs % 1000000;
            if (setsockopt(iaxSockFd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)) < 0) 
                return { .code = -5 };

            struct sockaddr_storage respAddr;
            socklen_t respAddrLen = sizeof(respAddr);
            const unsigned readBufferSize = 2048;
            uint8_t readBuffer[readBufferSize];

            rc = recvfrom(iaxSockFd, readBuffer, readBufferSize, 0, 
                (sockaddr*)&respAddr, &respAddrLen);
            if (rc == -1)  {
                if (errno == EWOULDBLOCK || errno == EAGAIN) 
                    break;
                if (errno == EINTR)
                    continue;
                lastError = -10;
                break;
            }
            const uint64_t endTimeUs = clock.timeUs();

            IAX2FrameFull respFrame(readBuffer, rc);

            // Make sure we got a PONG back
            if (!respFrame.isTypeClass(FrameType::IAX2_TYPE_IAX, IAXSubclass::IAX2_SUBCLASS_IAX_PONG)) {
                lastError = -11;
                continue;
            }
            // To which poke? (the timestamp matches)
            int which = -1;
            for (unsigned i = 0; i <= attempt; i++)
                if (respFrame.getTimeStamp() == originTimes[i])
                    which = i;
            if (which < 0) {
                lastError = -12;
                continue;
            }

            if (which > 0 || attempt > 0)
                log.info("PONG to poke %d (of %u sent)", which + 1, attempt + 1);

            Result r;
            r.code = 0;
            strcpyLimited(r.addr4, dottedAddr, sizeof(r.addr4));
            r.port = iaxPort;
            r.pokeTimeMs = (endTimeUs - sendTimesUs[which]) / 1000;
            return r;
        }
        log.info("No PONG to poke %u", attempt + 1);
    }

    return { .code = lastError };
}

// How long the stats API has to answer (the greeting waits for it, and for the
// poke: see NET_TEST_TIMEOUT_MS in BridgeCall)
static const unsigned STATS_TIMEOUT_MS = 2500;

void Poker::loop(Log* log, Clock* clock, 
    threadsafequeue2<MessageCarrier>* reqQueue,
    threadsafequeue2<MessageCarrier>* respQueue, std::atomic<bool>* runFlag) {

    amp::setThreadName("NetDiag");
    amp::lowerThreadPriority();

    log->info("Start network diagnostic thread");

    while (runFlag->load()) {

        // Attempt to take a request off the request queue. This has a 
        // long timeout to avoid high CPU, but not too long because 
        // this block is on the critical path of exiting the thread.
        MessageCarrier msg;
        if (reqQueue->try_pop(msg, 500)) {
            if (msg.getType() == Message::Type::NET_DIAG_1_REQ) {
                Poker::Request req;
                memcpy(&req, msg.body(), sizeof(req));
                Poker::Result r = Poker::poke(*log, *clock, req);
                // What the node reports to the stats server (the software it
                // runs), unless the node isn't known at all
                req.statsApiUrl[sizeof(req.statsApiUrl) - 1] = 0;
                req.nodeNumber[sizeof(req.nodeNumber) - 1] = 0;
                if (req.statsApiUrl[0] != 0 && r.code != -1) {
                    const NodeStats::Info info = NodeStats::fetch(*log, req.statsApiUrl, 
                        req.nodeNumber, STATS_TIMEOUT_MS);
                    if (info.reporting) {
                        strncpy(r.appVersion, info.version.c_str(), sizeof(r.appVersion) - 1);
                        log->info("Node %s reports version %s to the stats server", 
                            req.nodeNumber, r.appVersion);
                    } else {
                        log->info("Node %s version not known: %s", req.nodeNumber, 
                            info.why.c_str());
                    }
                }
                MessageWrapper res(Message::Type::NET_DIAG_1_RES, 0, 
                    sizeof(Poker::Result), (const uint8_t*)&r, 0, 0);
                res.setSource(msg.getDestBusId(), msg.getDestCallId());
                res.setDest(msg.getSourceBusId(), msg.getSourceCallId());
                respQueue->push(res);
            }
        }
    }

    log->info("End network diagnostic thread");
}

}
