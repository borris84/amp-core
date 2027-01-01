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
#include <unistd.h>
#include <cctype>
#include <fcntl.h>
#include <stdint.h>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>

struct udphdr {
    int16_t uh_sport;
    int16_t uh_dport;
    int16_t uh_ulen;
    int16_t uh_sum;
};

#else
#include <errno.h>
#include <sys/socket.h>
#include <poll.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <sys/ioctl.h>
#ifdef __linux__
#include <linux/sockios.h> // Required for SIOCOUTQ
#endif
#include <netinet/udp.h>
#endif

#include <sys/types.h>

#include <cstring>
#include <cmath>
#include <iostream>
#include <algorithm>
#include <random>
#include <ctime>

#include "kc1fsz-tools/Common.h"
#include "kc1fsz-tools/NetUtils.h"
#include "kc1fsz-tools/Log.h"
#include "kc1fsz-tools/MicroDNS.h"
#include "kc1fsz-tools/md5/md5.h"

#include "LineIAX2.h"
#include "LinksFile.h"
#include "PrivateNodes.h"
#include "IAX2FrameFull.h"
#include "IAX2Util.h"
#include "LinkList.h"
#include "MessageConsumer.h"
#include "Message.h"
#include "amp/SequencingBufferStd.h"

using namespace std;

#define MAX_TEXT_MESSAGE_SIZE (160 * 6 * 2)

static unsigned AUDIO_TICK_MS = 20;
static const uint32_t NORMAL_PING_INTERVAL_MS = 21 * 1000;
static const uint32_t FAST_PING_INTERVAL_MS = 2 * 1000;
// #### TODO: CLEAN UP
// How long can the call go without receiving any messages before 
// a hangup is generated.
#define INACTIVITY_TIMEOUT_MS (60 * 1000)
// How long we will wait around before cleaning up a terminated call. 
// This window is used to allow time to re-transmit and unacknowledged messages.
static const uint32_t TERMINATION_TIMEOUT_MS = 5 * 1000;
// How long we wait for the ASL API to validate an app token
static const uint32_t APPAUTH_TIMEOUT_MS = 6 * 1000;
// The IAX user and MD5 secret used by apps (ASL3 [allstar-public] in iax.conf)
static const char* APPAUTH_USER = "allstar-public";
static const char* APPAUTH_SECRET = "allstar";
// How long we wait for the ASL API to give us an app token (app login)
static const uint32_t APPTOKEN_TIMEOUT_MS = 10 * 1000;
// How long we wait for a callee to respond to our NEW
#define CALL_INITIATION_TIMEOUS_MS (2000)
// How long we wait for a DNS response
#define DNS_REQUEST_TIMEOUT_MS (500)

// #### TODO: CONFIGURATION
static const char* DNS_IP_ADDR = "208.67.222.222";

// The size of the IAX2 socket transmit buffer. This is adjusted
// upwards to help with the large transmission case.
#define IAX_SOCKET_SNDBUF_BYTES (512 * 1024)

// Controls how quickly we start to re-transmit on missing ACK.
// Is appears that we need to be pretty aggressive about this 
// to keep Asterisk happy.
#define RETRANSMIT_INTERVAL_MS (1000)
// The least time between two VNAKs for the same gap
#define VNAK_INTERVAL_MS (100)
// How often the log may say that VNAKs came in or a retransmit buffer is full
#define VNAK_LOG_MS (10 * 1000)
// Controls the maximum number of messages that are allowed in the 
// retransmit buffer
#define RETRANSMIT_COUNT_LIMIT (16)

// Controls how long we wait for a HANGUP after sending TEXT !!DISCONNECT!!
#define DISCONNECT_TIMEOUT_MS (2000)

namespace kc1fsz {

// A voice frame can be sent as a full frame, so the largest must fit
static_assert(MAX_VOICE_FRAME_SIZE <= IAX2FrameFull::MAX_BODY_LEN, 
    "Voice frames must fit in a full frame");

static uint32_t alignToTick(uint32_t ts, uint32_t tick) {
    return (ts / tick) * tick;
}

LineIAX2::LineIAX2(Log& log, Log& traceLog, Clock& clock, int busId,
    MessageConsumer& bus, NumberAuthorizer* destAuth, NumberAuthorizer* sourceAuth,
    LocalRegistry* locReg, LocalAuthenticator* locAuth,
    unsigned destLineId, const char* publicUser,
    LineIAX2::Call* callSpace, unsigned callSpaceLen)
:   _log(log),
    _traceLog(traceLog),
    _clock(clock),
    _busId(busId),
    _bus(bus),
    _destAuthorizer(destAuth),
    _sourceAuthorizer(sourceAuth),
    _locReg(locReg),
    _locAuth(locAuth),
    _destLineId(destLineId),
    _publicUser(publicUser),
    _startTime(clock.time()),
    _calls(callSpace),
    _maxCalls(callSpaceLen) {
    // One-time initialization of calls
    for (unsigned i = 0; i < callSpaceLen; i++)
        _calls[i].init(this, &_clock);
    _privateKeyHex[0] = 0;
    _pokeAddr[0] = 0;
    _pokeNodeNumber[0] = 0;
    //strcpyLimited(_dnsRoot, "allstarlink.org", sizeof(_dnsRoot));
}

LineIAX2::~LineIAX2() {
}

void LineIAX2::setASLDNSRoot(const char* dnsRoot) {
    if (dnsRoot)
        strcpyLimited(_aslDnsRoot, dnsRoot, sizeof(_aslDnsRoot));
}

void LineIAX2::setPokeAddr(const char* addrAndPort) {
    if (addrAndPort)
        strcpyLimited(_pokeAddr, addrAndPort, sizeof(_pokeAddr));
    else 
        _pokeAddr[0] = 0;
}

void LineIAX2::setPokeNodeNumber(const char* nodeNumber) {
    if (nodeNumber)
        strcpyLimited(_pokeNodeNumber, nodeNumber, sizeof(_pokeNodeNumber));
    else 
        _pokeNodeNumber[0] = 0;
}

void LineIAX2::setPrivateKey(const char* privateKeyHex) {
    if (privateKeyHex)
        strcpyLimited(_privateKeyHex, privateKeyHex, sizeof(_privateKeyHex));
    else 
        _privateKeyHex[0] = 0;
}

void LineIAX2::setCallSign(const char* callSign) { 
    if (callSign)
        strcpyLimited(_callSign, callSign, sizeof(_callSign)); 
    else 
        _callSign[0] = 0;
}

int LineIAX2::open(short addrFamily, int listenPort) {

    // If the configuration isn't changing then ignore the request
    if (addrFamily == _addrFamily &&
        _iaxListenPort == listenPort &&
        _iaxSockFd != -1 &&
        _dnsSockFd != -1) {
        return 0;
    }

    close();

    _addrFamily = addrFamily;
    _iaxListenPort = listenPort;

    // UDP open/bind
    int iaxSockFd = socket(_addrFamily, SOCK_DGRAM, 0);
    if (iaxSockFd < 0) {
        _log.error("Unable to open IAX port (%d)", errno);
        return -1;
    }    

    // #### TODO RAAI TO ADDRESS LEAKS BELOW
    
    int optval = 1; 
    // This allows the socket to bind to a port that is in TIME_WAIT state,
    // or allows multiple sockets to bind to the same port (useful for multicast).
    if (setsockopt(iaxSockFd, SOL_SOCKET, SO_REUSEADDR, (const char*)&optval, sizeof(optval)) < 0) {
        _log.error("IAX setsockopt SO_REUSEADDR failed (%d)", errno);
        ::close(iaxSockFd);
        return -1;
    }

#ifndef _WIN32
    optval = _txSocketBufferAsk ? _txSocketBufferAsk : IAX_SOCKET_SNDBUF_BYTES;
    if (setsockopt(iaxSockFd, SOL_SOCKET, SO_SNDBUF, (const char*)&optval, sizeof(optval)) == -1) {
        _log.error("Failed to adjust socket send buffer");
    }
    if (_rxSocketBufferAsk) {
        optval = _rxSocketBufferAsk;
        if (setsockopt(iaxSockFd, SOL_SOCKET, SO_RCVBUF, (const char*)&optval, sizeof(optval)) == -1)
            _log.error("Failed to adjust socket receive buffer");
    }
    // Linux reports double what it was given (the rest is its bookkeeping),
    // and gives at most net.core.rmem_max / wmem_max
    if (_rxSocketBufferAsk || _txSocketBufferAsk) {
        int got[2] = { 0, 0 };
        const int opt[2] = { SO_RCVBUF, SO_SNDBUF };
        const unsigned ask[2] = { _rxSocketBufferAsk,
            _txSocketBufferAsk ? _txSocketBufferAsk : (unsigned)IAX_SOCKET_SNDBUF_BYTES };
        for (unsigned i = 0; i < 2; i++) {
            socklen_t len = sizeof(got[i]);
            if (getsockopt(iaxSockFd, SOL_SOCKET, opt[i], &got[i], &len) < 0)
                got[i] = 0;
        }
        _log.info("IAX socket buffers: receive %d KB, send %d KB", got[0] / 1024, got[1] / 1024);
        for (unsigned i = 0; i < 2; i++) {
            if (ask[i] && got[i] > 0 && (unsigned)got[i] < ask[i])
                _log.info("The IAX socket's %s buffer is %d KB of the %u KB asked for: raise it with "
                    "sysctl -w net.core.%s=%u (and in /etc/sysctl.d/ to keep it)",
                    i == 0 ? "receive" : "send", got[i] / 1024, ask[i] / 1024,
                    i == 0 ? "rmem_max" : "wmem_max", ask[i]);
        }
    }

    // Get the current send buffer size
    {
        int bufferSize = 0;
        socklen_t optlen = sizeof(bufferSize);
        if (getsockopt(iaxSockFd, SOL_SOCKET, SO_SNDBUF, &bufferSize, &optlen) < 0) {
            _log.error("Unable to get TX buffer size");
        } else {
            _txSocketBufferSize = bufferSize;
        }
    }
#endif

    struct sockaddr_storage servaddr;
    memset(&servaddr, 0, sizeof(servaddr));
    servaddr.ss_family = _addrFamily;
    
    if (_addrFamily == AF_INET) {
        // Bind to all interfaces
        // Or, specify a particular IP address: servaddr.sin_addr.s_addr = inet_addr("127.0.0.1");
        // TODO: Allow this to bec controlled
        ((sockaddr_in&)servaddr).sin_addr.s_addr = INADDR_ANY;
        ((sockaddr_in&)servaddr).sin_port = htons(_iaxListenPort);
    } else if (_addrFamily == AF_INET6) {
        // To bind to all available IPv6 interfaces
        // TODO: Allow this to bec controlled
        ((sockaddr_in6&)servaddr).sin6_addr = in6addr_any; 
        ((sockaddr_in6&)servaddr).sin6_port = htons(_iaxListenPort);
    } else {
        assert(false);
    }

    // (macOS takes only the size that goes with the address family)
    if (::bind(iaxSockFd, (const struct sockaddr*)&servaddr, 
        getIPAddrSize((const sockaddr&)servaddr)) < 0) {
        _log.error("Unable to bind to IAX port (%d)", errno);
        ::close(iaxSockFd);
        return -1;
    }

    if (makeNonBlocking(iaxSockFd) != 0) {
        _log.error("open fcntl failed (%d)", errno);
        ::close(iaxSockFd);
        return -1;
    }

    // Setup a port for DNS activity
    int dnsSockFd = socket(AF_INET, SOCK_DGRAM, 0);
    if (dnsSockFd < 0) {
        ::close(iaxSockFd);
        return -1;
    }

    optval = 1; 
    // This allows the socket to bind to a port that is in TIME_WAIT state,
    // or allows multiple sockets to bind to the same port (useful for multicast).
    if (setsockopt(dnsSockFd, SOL_SOCKET, SO_REUSEADDR, (const char*)&optval, sizeof(optval)) < 0) {
        _log.error("DNS setsockopt SO_REUSEADDR failed (%d)", errno);
        return -1;
    }

    struct sockaddr_in servaddr4;
    memset(&servaddr4, 0, sizeof(servaddr4));
    servaddr4.sin_family = AF_INET;
    // Bind to all interfaces
    servaddr4.sin_addr.s_addr = INADDR_ANY;
    // Bind to any port
    servaddr4.sin_port = htons(0);
    if (::bind(dnsSockFd, (const struct sockaddr*)&servaddr4, sizeof(servaddr4)) < 0) {
        _log.error("Failed to bind to DNS port");
        ::close(iaxSockFd);
        ::close(dnsSockFd);
        return -1;
    }
    // Make non-blocking
    if (makeNonBlocking(dnsSockFd) != 0) {
        _log.error("Failed to make DNS socket non-blocking %d", errno);
        ::close(iaxSockFd);
        ::close(dnsSockFd);
        return -1;
    }

    _iaxSockFd = iaxSockFd;
    _dnsSockFd = dnsSockFd;

    if (_captureEnabled)    
        _openCapture();

    return 0;
}

void LineIAX2::close() {   

    if (_captureEnabled)    
        _closeCapture();

    // Clean up all of the calls
    for (unsigned i = 0; i < _maxCalls; i++)
        _calls[i].reset();

    if (_iaxSockFd) 
        ::close(_iaxSockFd);
    if (_dnsSockFd) 
        ::close(_dnsSockFd);
    _iaxSockFd = -1;
    _dnsSockFd = -1;
    _iaxListenPort = 0;
    _addrFamily = 0;
} 

void LineIAX2::setAppLogin(AppTokenSource* source, const char* callsign) {
    _appTokenSource = source;
    _appLoginCall.clear();
    // (ASL002: the call sign in upper case)
    for (const char* p = callsign ? callsign : ""; *p; p++)
        if (!isspace((unsigned char)*p))
            _appLoginCall += (char)toupper((unsigned char)*p);
}

// TEST URI: iax:radio@52.8.197.124:4569/61057,NONE

int LineIAX2::call(const char* localNumber, const char* targetNode,
    CODECType desiredCodec) {  

    _log.info("Request to call %s -> %s", localNumber, targetNode);

    // (ex: amp-server, which opens its port once it has its configuration)
    if (_iaxSockFd < 0)
        return -10;

    // It's possible that the node has been specified in explicit 
    // format: iax:radio@127.0.0.1:4569/1951,NONE. If so, parse out the other
    // pieces too.
    IAXURIParameters targetParams = { 0 };
    // The node this call is to, if its URI may ask for another number
    std::string privateNode;
    if (strncmp(targetNode, "iax:", 4) == 0)
        targetParams = parseIAXURI(targetNode);
    else {
        // Check to see if there is a mapping in the local registry.
        // Presumably this would be used for private nodes.
        fixedstring localTarget;
        std::string privateUri;
        if (_locReg && _locReg->lookup(targetNode, localTarget)) {
            _log.info("Local registry was used %s -> %s", targetNode, localTarget.c_str());
            targetParams = parseIAXURI(localTarget.c_str());
        }
        // Another node on this port (ex: EchoLink's own node): over the loopback
        else if (_nodeLines.count(targetNode) && _addrFamily == AF_INET && _iaxListenPort > 0) {
            char uri[96];
            snprintf(uri, sizeof(uri), "iax:%s@127.0.0.1:%d/%s,NONE", _publicUser.c_str(),
                _iaxListenPort, targetNode);
            _log.info("%s is a node on this port: %s", targetNode, uri);
            targetParams = parseIAXURI(uri);
        }
        // A private node: its URI
        else if (_privateNodes && _privateNodes->lookup(targetNode, privateUri)) {
            _log.info("%s is a private node: %s", targetNode, privateUri.c_str());
            targetParams = parseIAXURI(privateUri.c_str());
            privateNode = targetNode;
        }
        // If there is no local mapping then all we have is the node number
        else 
            strcpyLimited(targetParams.number, targetNode, sizeof(targetParams.number));
    }

    // At the very least, a target number needs to have been specified
    if (targetParams.number[0] == 0)
        return -9;

    // App login: a node by number (or an explicit allstar-public target) is called
    // as an app. Private nodes, this program's other nodes and other IAX users 
    // (ex: radio@ in a URI) are called as before.
    const bool appLogin = isAppLogin() && privateNode.empty() &&
        (targetParams.username[0] == 0 || strcmp(targetParams.username, APPAUTH_USER) == 0);

    // Handle defaults
    if (targetParams.username[0] == 0)
        strcpyLimited(targetParams.username, _publicUser.c_str(), sizeof(targetParams.username));

    // A channel call to another hub ("<node>+ch<N>")
    std::string targetNumber = targetParams.number;
    const int trunkChannel = splitTrunkChannel(targetNumber);
    if (trunkChannel < 0)
        return -4;
    strcpyLimited(targetParams.number, targetNumber.c_str(), sizeof(targetParams.number));

    // Everything here knows a private node by its own number, whatever number
    // its URI asks for (ex: 51018=radio@host/151018,NONE)
    const std::string dialNumber = targetParams.number;
    if (!privateNode.empty())
        strcpyLimited(targetParams.number, privateNode.c_str(), sizeof(targetParams.number));

    // Make sure we don't have an active call already to the same target number
    // (a hub's channel calls are each their own)
    bool found = false;

    _visitActiveCallsIf(
        // Visitor
        [&found, localNumber, &targetParams, &log = _log](const Call& call) {
            log.info("%s -> %s already linked in call %u", localNumber, 
                targetParams.number, call.localCallId);
            found = true;
        },
        // Predicate
        [&localNumber, &targetParams, trunkChannel](const Call& call) {
            return call.remoteNumber == targetParams.number && 
                call.trunkChannel == (unsigned)trunkChannel && !call.terminateInProcess();
        }
    );

    if (found)
        return -1;

    // Allocate a call
    int callIx = _allocateCallIx();
    if (callIx == -1) 
        return -2; 

    assert((unsigned)callIx < _maxCalls);
    Call& call = _calls[callIx];

    call.reset();

    call.localNumber = localNumber;
    call.remoteNumber = targetParams.number;
    if (dialNumber != targetParams.number)
        call.dialNumber = dialNumber.c_str();
    call.callUser = targetParams.username;
    call.password = targetParams.password;
    call.trunkChannel = trunkChannel;
    call.trunk = !_trunkUser.empty() && call.callUser == _trunkUser.c_str();
    call.callingName = _callSign;
    if (appLogin) {
        call.appLogin = true;
        call.callUser = APPAUTH_USER;
        call.password = APPAUTH_SECRET;
        // (the CALLING_NAME is TOKEN/CALLSIGN, once there is a token)
        call.callingName = "";
    }
    // The CODEC asked for: the first of the priority list, if the program set
    // one (see setCodecPriority()), otherwise slin16
    if (desiredCodec == CODECType::IAX2_CODEC_UNKNOWN) {
        uint64_t prefs[1];
        desiredCodec = (isCodecPriorityConfigured() && getCodecPrefs(prefs, 1) == 1) ?
            (CODECType)prefs[0] : CODECType::IAX2_CODEC_SLIN_16K;
    }
    call.desiredCodec = desiredCodec;
    call.side = Call::Side::SIDE_CALLER;
    // Move back a few ms to make sure that the elapsed time is always positive
    // in some of the dispense operations below.
    call.localStartMs = _clock.time() - AUDIO_TICK_MS;
    call.lastLagrqMs = _clock.time();
    call.lastFrameRxMs = _clock.time();

    // If an explicit address was specified 
    if (targetParams.hostname[0] != 0) {
        _log.info("Address provided");
        struct sockaddr_storage targetAddr;
        memset(&targetAddr, 0, sizeof(sockaddr_storage));
        // #### TODO: IPv6
        targetAddr.ss_family = AF_INET;
        setIPPort(targetAddr, targetParams.port);
        in_addr numeric;
        const bool isNumeric = inet_pton(AF_INET, targetParams.hostname, &numeric) == 1;
        if (isNumeric)
            setIPAddr(targetAddr, targetParams.hostname);
        memcpy(&call.peerAddr, &targetAddr, getIPAddrSize((const sockaddr&)targetAddr));
        if (isNumeric)
            call.setState(Call::State::STATE_INITIATION_REQUESTED);
        else {
            // A host name: looked up for every call, the address can change
            call.lookupHost = targetParams.hostname;
            call.dnsRequestId = _dnsRequestIdCounter++;
            if (_sendDNSRequestA(call.dnsRequestId, targetParams.hostname) != 0)
                call.setState(Call::State::STATE_LOOKUP_FAILED);
            else
                call.setState(Call::State::STATE_LOOKUP_WAIT_1, DNS_REQUEST_TIMEOUT_MS,
                    Call::State::STATE_LOOKUP_FAILED);
        }
        call.active = true;
    }
    // Otherwise, we're in a state that will trigger a DNS lookup that will convert
    // the node number into a host/port number.
    else {
        call.setState(Call::State::STATE_LOOKUP_REQUESTED);
        call.active = true;
    }

    // NOTICE: Be careful, at this point a call has been allocated so if
    // **anything** goes wrong it needs to be cleaned up to avoid a call leak!

    return 0;
}

unsigned LineIAX2::_dropIf(std::function<bool(const Call& call)> pred) {
    unsigned count = 0;
    _visitActiveCallsIf(
        // Visitor
        [this, &count](Call& call) {
            _log.info("Hanging up call %u to node %s", 
                call.localCallId, call.remoteNumber.c_str());
            _hangupCall(call);
            count++;
        },
        pred
    );
    return count;
}

int LineIAX2::drop(const char* localNumber, const char* targetNumber) {

    _log.info("Request to drop %s -> %s", localNumber, targetNumber);

    unsigned count = _dropIf(
        [localNumber, targetNumber](const Call& call) {
            return call.remoteNumber == targetNumber && 
              (strcmp("*", localNumber) == 0 || call.localNumber == localNumber) && 
               !call.terminateInProcess();
        }
    );
    return count > 0 ? 0 : -1;
}

int LineIAX2::dropCall(unsigned callId) {

    _log.info("Request to drop call %u", callId);

    unsigned count = _dropIf(
        [callId](const Call& call) {
            return call.localCallId == callId && !call.terminateInProcess();
        }
    );
    return count > 0 ? 0 : -1;
}

void LineIAX2::dropAllNonPermanent() {
    _dropIf([](const Call& call) {
            return !call.terminateInProcess();
        }
    );
}

void LineIAX2::dropAllOutbound() {
    _dropIf([](const Call& call) {
            return !call.terminateInProcess();;
        }
    );
}

bool LineIAX2::sendText(unsigned localCallId, const char* text) {
    for (unsigned i = 0; i < _maxCalls; i++) {
        Call& call = _calls[i];
        if (!call.active || call.localCallId != localCallId)
            continue;
        IAX2FrameFull frame;
        frame.setHeader(call.localCallId, call.remoteCallId, call.dispenseElapsedMs(_clock), 
            call.outSeqNo, call.expectedInSeqNo, FrameType::IAX2_TYPE_TEXT, 0);
        // (including the null, as app_rpt sends it)
        frame.setBody((const uint8_t*)text, std::min((unsigned)strlen(text) + 1, 
            (unsigned)IAX2FrameFull::MAX_BODY_LEN));
        _sendFrameToPeer(frame, call);
        return true;
    }
    return false;
}

void LineIAX2::_sendTelemetry(const Call& from, const std::string& text) {
    // (the trunks between hubs too, or nobody hears which hub a node is on, but only once 
    // each: not on the calls that carry a channel)
    if (!_linkTelemetry || from.trunkChannel != 0 || from.backdoor || text.size() > 200 ||
        std::any_of(text.begin(), text.end(), [](unsigned char c) { return c < ' ' || c > '~'; }))
        return;
    const uint32_t now = _clock.time();
    std::erase_if(_telemetrySent, [now](const auto& s) { return now - s.second > 5000; });
    if (_telemetrySent.size() >= 200 || !_telemetrySent.insert({ text, now }).second)
        return;
    // (nor to the node that said it first)
    const size_t end = text.find(' ', 2);
    const std::string origin = end == std::string::npos ? "" : text.substr(2, end - 2);
    for (unsigned i = 0; i < _maxCalls; i++) {
        const Call& c = _calls[i];
        if (c.active && c.state == Call::State::STATE_UP && c.localCallId != from.localCallId && 
            c.trunkChannel == 0 && !c.backdoor && c.localNumber == from.localNumber &&
            origin != c.remoteNumber.c_str())
            sendText(c.localCallId, text.c_str());
    }
}

void LineIAX2::_linkTold(Call& call, bool up) {
    if (call.toldUp == up)
        return;
    call.toldUp = up;
    const std::string me = call.localNumber.c_str(), node = call.remoteNumber.c_str();
    // (as app_rpt: a link that has another call of the same node is still there)
    if (!up)
        for (unsigned i = 0; i < _maxCalls; i++)
            if (_calls[i].active && &_calls[i] != &call && _calls[i].toldUp && 
                _calls[i].localNumber == call.localNumber && _calls[i].remoteNumber == call.remoteNumber)
                return;
    if (!me.empty() && !node.empty())
        _sendTelemetry(call, "T " + me + (up ? " CONNECTED," + me + "," : " REMDISC,") + node);
}

unsigned LineIAX2::_destLineForNumber(const char* localNumber) const {
    if (localNumber && !_nodeLines.empty()) {
        auto it = _nodeLines.find(localNumber);
        if (it != _nodeLines.end())
            return it->second;
    }
    return _destLineId;
}

unsigned LineIAX2::_destLineFor(const Call& call) const {
    return _destLineForNumber(call.localNumber.c_str());
}

int LineIAX2::splitTrunkChannel(std::string& number) {
    return amp::LinksFile::splitTrunkChannel(number);
}

void LineIAX2::_peerInfo(const Call& call, PayloadCallStart& payload) {
    payload.trunk = call.trunk;
    payload.trunkChannel = call.trunkChannel;
    const sockaddr& a = (const sockaddr&)call.peerAddr;
    formatIPAddr(a, payload.peerIp, sizeof(payload.peerIp));
    if (a.sa_family == AF_INET)
        payload.peerPort = ntohs(((const sockaddr_in&)a).sin_port);
    else if (a.sa_family == AF_INET6)
        payload.peerPort = ntohs(((const sockaddr_in6&)a).sin6_port);
}

void LineIAX2::processManagementCommand(const char* cmd) {  
    fixedstring tokensStore[8];
    fixedqueue<fixedstring> tokens(tokensStore, 8);
    if (tokenize(cmd, ' ', tokens) == 0) {
        /* Making a call:
        Token 0 rpt
        Token 1 cmd
        Token 2 99999
        Token 3 ilink
        Token 4 3
        Token 5 55553
        */
        if (tokens.size() == 6 && 
            tokens.at(0) == "rpt" && tokens.at(1) == "cmd" && tokens.at(4) == "3") {
            call(tokens.at(2).c_str(), tokens.at(5).c_str());
        }
        /* Disconnecting all calls:
        Token 0 rpt
        Token 1 cmd
        Token 2 99999
        Token 3 ilink
        Token 4 6
        Token 5 0
        */
        else if (tokens.size() == 6 && 
            tokens.at(0) == "rpt" && tokens.at(1) == "cmd" && tokens.at(4) == "6") {
            dropAllNonPermanent();
        }
    }
}

int LineIAX2::getPolls(pollfd* fds, unsigned fdsCapacity) {
    if (fdsCapacity < 2) 
        return -1;
    int used = 0;
    if (_iaxSockFd != -1) {
        // We're only watching for receive events
        fds[used].fd = _iaxSockFd;
        fds[used].events = POLLIN;
        used++;
    }
    if (_dnsSockFd != -1) {
        fds[used].fd = _dnsSockFd;
        fds[used].events = POLLIN;
        used++;
    }
    return used;
}

// These are background tasks that need the fastest possible response
bool LineIAX2::run2() {   
    bool w1 = _processInboundIAXData();
    bool w2 = _processInboundDNSData();
    return w1 || w2;
}

// These are the tasks that aren't quite as time-sensitive
void LineIAX2::audioRateTick(uint32_t) {
    _progressCalls();
}

//static unsigned dropRecvCount = 0;

bool LineIAX2::_processInboundIAXData() {

    if (_iaxSockFd == -1)
        return false;

    // Check for new data on the socket
    // ### TODO: MOVE TO CONFIG AREA
    const unsigned readBufferSize = 2048;
    uint8_t readBuffer[readBufferSize];
    struct sockaddr_storage peerAddr;
    socklen_t peerAddrLen = sizeof(peerAddr);
// Windows uses slightly different types on the socket calls
#ifdef _WIN32    
    int rc = recvfrom(_iaxSockFd, (char*)readBuffer, readBufferSize, 0, (sockaddr*)&peerAddr, &peerAddrLen);
#else
    int rc = recvfrom(_iaxSockFd, readBuffer, readBufferSize, 0, (sockaddr*)&peerAddr, &peerAddrLen);
#endif
    if (rc == 0) {
        return false;
    } 
#ifdef _WIN32
    else if (rc == -1 && WSAGetLastError() == WSAEWOULDBLOCK) {
        return false;
    }
#else
    else if (rc == -1 && errno == EAGAIN) {
        return false;
    } 
#endif
    else if (rc > 0) {
        // #### TEMP: Drop packets to test recovery
        //if (++dropRecvCount % 10 == 0) {
        //    _log.info("Dropped inbound packet");
        //    return true;
        //}
        // Capture/trace
        _captureRxPacket(readBuffer, rc, (const sockaddr&)peerAddr);
        // The actual processing of the received packet
        _processReceivedIAXPacket(readBuffer, rc, (const sockaddr&)peerAddr, _clock.time());
        // Return back to be nice, but indicate that there might be more
        return true;
    } else {
        // #### TODO: ERROR COUNTER
        _log.error("IAX2 read error %d/%d", rc, errno);
        return false;
    }
}

bool LineIAX2::_processInboundDNSData() {

    if (_dnsSockFd == -1)
        return false;

    // Check for new data on the socket
    // ### TODO: MOVE TO CONFIG AREA
    const unsigned readBufferSize = 512;
    uint8_t readBuffer[readBufferSize];
    struct sockaddr_storage peerAddr;
    socklen_t peerAddrLen = sizeof(peerAddr);
// Windows uses slightly different types on the socket calls
#ifdef _WIN32    
    int rc = recvfrom(_dnsSockFd, (char*)readBuffer, readBufferSize, 0, (sockaddr*)&peerAddr, &peerAddrLen);
#else
    int rc = recvfrom(_dnsSockFd, readBuffer, readBufferSize, 0, (sockaddr*)&peerAddr, &peerAddrLen);
#endif
    if (rc == 0) {
        return false;
    } 
#ifdef _WIN32
    else if (rc == -1 && WSAGetLastError() == WSAEWOULDBLOCK) {
        return false;
    }
#else
    else if (rc == -1 && errno == EAGAIN) {
        return false;
    } 
#endif
    else if (rc > 0) {
        _processReceivedDNSPacket(readBuffer, rc, (const sockaddr&)peerAddr);
        // Return back to be nice, but indicate that there might be more
        return true;
    } else {
        // #### TODO: ERROR COUNTER
        _log.error("DNS read error %d/%d", rc, errno);
        return false;
    }
}

void LineIAX2::_processReceivedIAXPacket(
    const uint8_t* potentiallyDangerousBuf, unsigned bufLen,
    const sockaddr& peerAddr, uint32_t rxStampMs) {
    if (potentiallyDangerousBuf[0] & 0b10000000)
        _processFullFrame(potentiallyDangerousBuf, bufLen, peerAddr, rxStampMs);
    else 
        _processMiniFrame(potentiallyDangerousBuf, bufLen, peerAddr, rxStampMs);
}

/**
 * This gets called to process a full frame. IMPORTANT: At this
 * stage the message has not been validated in any way and is
 * not necessarily part of a call. USE EXTREME CAUTION WHEN 
 * HANDLING THE MESSAGE.
 */
void LineIAX2::_processFullFrame(const uint8_t* potentiallyDangerousBuf, 
    unsigned bufLen,
    const sockaddr& peerAddr, uint32_t rxStampMs) {

    char ipStr[64];
    formatIPAddr(peerAddr, ipStr, 64);

    if (_trace) {
        _log.info("From %s (len=%d)", ipStr, bufLen);
    }

    // Up to the largest full frame we handle (ex: a 20ms SLIN_48K voice frame)
    if (bufLen < 12 || bufLen > IAX2FrameFull::MAX_BUF_LEN) {
        _log.error("Malformed packet from %s", ipStr);
        // TODO: CHECK SECURITY (LENGTH)
        _log.infoDump("Malformed", potentiallyDangerousBuf, bufLen);
        return;
    }

    // SECURITY: This has internal limits on how much of the buffer
    // it will accept.
    const IAX2FrameFull frame(potentiallyDangerousBuf, bufLen);

    if (_trace) {
        char msg[128];
        snprintf(msg, 128, "<==== %s SC=%d DC=%d OS=%d IS=%d TY=%d SC=%d %s",
            ipStr,
            frame.getSourceCallId(), frame.getDestCallId(), 
            frame.getOSeqNo(), frame.getISeqNo(),
            frame.getType(), frame.getSubclass(),
            iax2TypeDesc(frame.getType(), frame.getSubclass()));
        // Supress trace of voice frames
        if (!frame.isVOICE()) {
            // TOOD: CHECK SECURITY - MAKE SURE WE ARE LIMITTED
            _log.infoDump(msg, potentiallyDangerousBuf, bufLen);
        }
        else {
            _log.info(msg);
        }
    }

    // A local IAX user's registration (with any call number: it doesn't start
    // a call, and nothing is kept until it's answered)
    if (frame.getType() == FrameType::IAX2_TYPE_IAX &&
        (frame.getSubclass() == IAXSubclass::IAX2_SUBCLASS_IAX_REGREQ ||
         frame.getSubclass() == IAXSubclass::IAX2_SUBCLASS_IAX_REGREL)) {
        _handleRegistration(frame, peerAddr);
        return;
    }

    // Determine whether we are associated with an existing call or not
    uint16_t destCallId = frame.getDestCallId();

    // If there is no active call then handle the startup condition.
    // In this case there is no state-dependent behavior because there 
    // is no state being tracked yet.
    if (destCallId == 0) {

        if (frame.isNEW()) {
        
            _log.info("NEW call received from %s", ipStr);

            // The very first level of authentication uses the calltoken protocol
            // to validate the caller's source IP address.
            if (_authorizeWithCalltoken && !_callTokenWaived(frame)) {

                // Create a token relevant to this NEW request
                char tokenClear[128];
                snprintf(tokenClear, 128, "T:%s:%X", ipStr, _startTime);
                MD5_CTX md5Ctx;
                MD5Init(&md5Ctx);
                MD5Update(&md5Ctx, (unsigned char*)tokenClear, strlen(tokenClear));
                unsigned char tokenHashed[16];
                char tokenHashedText[33];
                MD5Final(tokenHashed, &md5Ctx);
                MD5DigestToText(tokenHashed, tokenHashedText);

                // Check to see if the call token is available.  
                char token[65];
                bool hasToken = frame.getIE_str(54, token, 65);

                // If no token generate a challenge so that the caller comes back 
                // with it the next time.
                if (!hasToken || (hasToken && token[0] == 0)) {

                    _log.info("NEW received with no token: %s", ipStr);

                    IAX2FrameFull callTokenFrame;
                    callTokenFrame.setHeader(
                        // For now the source call ID is set to 1
                        1, 
                        // We give back the callers call ID
                        frame.getSourceCallId(), 
                        // We give back the caller's timestamp
                        frame.getTimeStamp(),
                        0, 1, 6, 40);
                    callTokenFrame.addIE_str(54, tokenHashedText);
                    // Send back to the same address we received
                    _sendFrameToPeer(callTokenFrame, peerAddr);
                    return;
                } 
                // If a NEW with a token has been provided then setup an inbound
                // call for real.
                else {
                    if (strcmp(token, tokenHashedText) != 0) {
                        _log.info("NEW received with invalid token: %s", ipStr);
                        _sendREJECT(destCallId, peerAddr, "Unknown");
                        return;
                    }
                    else {
                        _log.info("NEW received with valid token: %s", ipStr);
                    }
                }
            }

            // At this point a NEW has been received that has passed the CALLTOKEN
            // stage. Proceed with the next level of authentication.

            // Look for App Authentication (ASL002) callers. These follow the 
            // ASL3 [allstar-public] dialplan convention: the CALLING_NUMBER is 
            // the local node being connected to and the CALLING_NAME is 
            // TOKEN/CALLSIGN.
            char temp[33];
            const bool appUser = 
                frame.getIE_str(IEType::IAX2_IE_USERNAME, temp, sizeof(temp)) &&
                strcmp(temp, APPAUTH_USER) == 0;
            // An app's token is never accepted without validation, so app 
            // callers are turned away when app authentication isn't enabled
            // (like an ASL3 node without an [allstar-public] context). This 
            // is independent of the node authentication mode: unregistered 
            // nodes (USERNAME radio) can still be allowed in.
            if (appUser && _appAuthValidator == 0) {
                _log.info("App call rejected, app authentication is not enabled");
                _sendREJECT(destCallId, peerAddr, "Authentication failed");
                return;
            }
            const bool isAppCall = appUser;

            // A local IAX user (any name but radio, the app user and the trunk
            // user, found in the users)
            LocalIAXUser localUser;
            bool isLocalUser = false;
            if (!appUser && _localUsers && 
                frame.getIE_str(IEType::IAX2_IE_USERNAME, temp, sizeof(temp)) &&
                strcmp(temp, "radio") != 0 && 
                (_trunkUser.empty() || strcmp(temp, _trunkUser.c_str()) != 0))
                isLocalUser = _localUsers->find(temp, localUser);

            // IMPORTANT: The target number comes in with a leading "3"
            // which is removed here.
            fixedstring targetNumber;
            bool found = frame.getIE_str(1, temp, 33);
            // NOTE: It's not completely clear, but it 
            // appears that some stations send the number
            // with a leading "3" and some do not.  There
            // are no ASL nodes that start with 3 so there 
            // must be some calling convention here.
            // 
            // If a leading "3" is provided we ignore it.
            if (found && temp[0] == '3') {
                targetNumber = temp + 1;
            } else if (found) {
                targetNumber = temp;
            } else if (!isAppCall) {
                _log.error("No target number provided");
                _sendREJECT(destCallId, peerAddr, "Called number missing");
                return;
            }

            // A channel call from another hub: "<node>+ch<N>"
            int trunkChannel = 0;
            {
                std::string t = targetNumber.c_str();
                trunkChannel = splitTrunkChannel(t);
                if (trunkChannel < 0) {
                    _sendREJECT(destCallId, peerAddr, "Wrong number");
                    return;
                }
                targetNumber = t.c_str();
            }

            fixedstring callingNumber;
            if (frame.getIE_str(IEType::IAX2_IE_CALLING_NUMBER, temp, 33))
                callingNumber = temp;
            // (an IAX client may not send one)
            else if (!isLocalUser) {
                _log.error("No calling number provided");
                _sendREJECT(destCallId, peerAddr, "Calling number missing");
                return;
            }

            // For apps the node being connected to is in the calling number
            // (NODENUM=${CALLERID(num)} in the ASL3 dialplan).
            if (isAppCall)
                targetNumber = callingNumber;

            if (_destAuthorizer &&
                !_destAuthorizer->isAuthorized(targetNumber.c_str())) {
                _log.error("Wrong number");
                _sendREJECT(destCallId, peerAddr, "Wrong number");
                return;
            }

            // A local user: the nodes it may call, and who it is (its callsign,
            // or the one in its caller ID). The secret is checked below.
            std::string localIdentity;
            if (isLocalUser) {
                char user[33] = { 0 };
                frame.getIE_str(IEType::IAX2_IE_USERNAME, user, sizeof(user));
                if (!localUser.nodes.empty() && std::find(localUser.nodes.begin(), 
                        localUser.nodes.end(), targetNumber.c_str()) == localUser.nodes.end()) {
                    _log.info("Local user %s may not call %s", user, targetNumber.c_str());
                    _sendREJECT(destCallId, peerAddr, "Wrong number");
                    return;
                }
                if (!localUser.callsign.empty())
                    localIdentity = localUser.callsign;
                else {
                    char callerName[80] = { 0 };
                    frame.getIE_str(IEType::IAX2_IE_CALLING_NAME, callerName, sizeof(callerName));
                    localIdentity = callsignOf(callerName);
                    if (localIdentity.empty())
                        localIdentity = callsignOf(callingNumber.c_str());
                    if (localIdentity.empty() && localUser.callsigns.empty()) {
                        // Nothing better than the user's name
                        localIdentity = user;
                        for (auto& ch : localIdentity) ch = toupper((unsigned char)ch);
                    }
                    if (localIdentity.empty() || (!localUser.callsigns.empty() && 
                        std::find(localUser.callsigns.begin(), localUser.callsigns.end(), 
                            localIdentity) == localUser.callsigns.end())) {
                        _log.info("Local user %s with the caller ID \"%s\" / \"%s\": %s", user, 
                            callerName, callingNumber.c_str(), localIdentity.empty() ?
                            "no callsign in it, refused" : "not one of its callsigns, refused");
                        _sendREJECT(destCallId, peerAddr, "Not allowed");
                        return;
                    }
                }
            }

            // NOTE: The source check doesn't apply to apps since they don't
            // have a node number.
            if (!isAppCall && !isLocalUser && _sourceAuthorizer &&
                !_sourceAuthorizer->isAuthorized(callingNumber.c_str())) {
                _log.info("Call from %s rejected", callingNumber.c_str());
                _sendREJECT(destCallId, peerAddr, "UNKNOWN");
                return;
            }

            fixedstring callingUser;
            if (frame.getIE_str(IEType::IAX2_IE_USERNAME, temp, sizeof(temp))) {
                callingUser = temp;
            } else {
                _log.error("No calling user provided");
                _sendREJECT(destCallId, peerAddr, "Calling user missing");
                return;
            }

            // This is optional, should contain the user's callsign for lookup
            // in public databases.
            fixedstring callingName;
            // App Authentication: TOKEN/CALLSIGN (or a legacy 12-character 
            // WebTransceiver token with no callsign)
            char appAuthToken[65] = { 0 };
            char appAuthCallsign[65] = { 0 };
            if (isAppCall) {
                char nameTemp[160];
                if (!frame.getIE_str(IEType::IAX2_IE_CALLING_NAME, nameTemp, sizeof(nameTemp)) ||
                    !parseAppAuthCallingName(nameTemp, appAuthToken, sizeof(appAuthToken),
                        appAuthCallsign, sizeof(appAuthCallsign))) {
                    _log.info("App call has missing/invalid token");
                    _sendREJECT(destCallId, peerAddr, "Authentication failed");
                    return;
                }
                _log.info("App call to %s from %s", targetNumber.c_str(), 
                    appAuthCallsign[0] ? appAuthCallsign : "(legacy client)");
            }
            else if (frame.getIE_str(IEType::IAX2_IE_CALLING_NAME, temp, sizeof(temp)))
                callingName = temp;

            // What CODECs are supported by the caller?
            uint64_t capableCodecs = 0;
            // Pre-2026-11 Ampersand peers are detected here since they use 
            // a different CODEC_PREFS mapping
            bool legacyAmpersandPeer = false;
            if (!_getCodecIE(frame, IEType::IAX2_IE_CAPABILITY_WIDE, 
                    IEType::IAX2_IE_CAPABILITY, &capableCodecs, &legacyAmpersandPeer)) {
                // Some apps send only the CODEC they want (FORMAT). Asterisk takes
                // that as what they can do (chan_iax2's check_access()), and so 
                // do we.
                uint64_t format = 0;
                if (_getCodecIE(frame, IEType::IAX2_IE_FORMAT_WIDE, IEType::IAX2_IE_FORMAT, &format) &&
                    format != 0) {
                    capableCodecs = format;
                    _log.info("No CODEC capability: the format %016llX is used for it", 
                        (unsigned long long)format);
                } else {
                    _log.error("No CODEC capability provided");
                    _sendREJECT(destCallId, peerAddr, "CODEC capability missing");
                    return;
                }
            }

            // If we're in a situation where the caller isn't capable of any of the 
            // codecs that we're capable of then reject the call.
            if ((capableCodecs & getSupportedCodecs()) == 0) {
                _log.error("No supported CODECs provided %016llX", 
                    (unsigned long long)capableCodecs);
                _sendREJECT(destCallId, peerAddr, "No supported CODECs");
                return;
            }

            // What CODECs are desired by the caller?
            //
            // Section 8.6.8 provides an important clarification:
            //
            // The purpose of the FORMAT information element is to indicate a single
            // preferred media CODEC.  When sent with a NEW message, the indicated
            // CODEC is the desired CODEC an IAX peer wishes to use for a call.
            // When sent with an ACCEPT message, it indicates the actual CODEC that
            // has been selected for the call.  Its data is represented in a 4-octet
            // bitmask according to Section 8.7.  
            uint64_t desiredCodec = 0;
            _getCodecIE(frame, IEType::IAX2_IE_FORMAT_WIDE, 
                IEType::IAX2_IE_FORMAT, &desiredCodec);

            // Get the caller's CODEC preferences (optional). This is represented a 
            // string which gets converted to a list of masks.
            // NOTE: Asterisk can send up to 32 preferences, and the IE 
            // read fails entirely if the buffer is too small.
            char codecPrefs[65] = { 0 };
            frame.getIE_str(IEType::IAX2_IE_CODEC_PREFS, codecPrefs, sizeof(codecPrefs));
            //_log.info("Caller CODEC preferences [%s]", codecPrefs);

            const unsigned preferredCodecsCapacity = 64;
            uint64_t preferredCodecs[preferredCodecsCapacity];
            const unsigned preferredCodecCount = parseCodecPref(codecPrefs, 
                preferredCodecs, preferredCodecsCapacity, legacyAmpersandPeer);
            if (legacyAmpersandPeer)
                _log.info("Caller is using the legacy Ampersand CODEC encoding");

            // Here we assign the CODEC based on what the caller said they 
            // could handle.
            //
            // From RFC section 6.2.3: 
            //
            // An ACCEPT response is issued when a NEW message 
            // is received, and authentication has taken place (if required).
            // It acknowledges receipt of a NEW message and indicates that 
            // the call leg has been set up on the terminating side, including 
            // assigning a CODEC.  An ACCEPT message MUST include the 'format' 
            // IE to indicate its desired CODEC to the originating peer.  The 
            // CODEC format MUST be one of the formats sent in the associated 
            // NEW command.
            //
            // Upon receipt of an ACCEPT, an ACK MUST be sent and the CODEC for 
            // the call MAY be configured using the 'format' IE from the received
            // ACCEPT.  The call then waits for an ANSWER, HANGUP, or other call
            // control signal.  (See Section 6.3.)  If a subsequent ACCEPT message
            // is received for a call that has already started, or has not sent a
            // NEW message, the message MUST be ignored.
            //
            // Section 8.6.8 provides an important clarification:
            //
            // The purpose of the FORMAT information element is to indicate a single
            // preferred media CODEC.  When sent with a NEW message, the indicated
            // CODEC is the desired CODEC an IAX peer wishes to use for a call.
            // When sent with an ACCEPT message, it indicates the actual CODEC that
            // has been selected for the call.  Its data is represented in a 4-octet
            // bitmask according to Section 8.7.  Only one 
            const unsigned ourPreferredCodecsCapacity = 8;
            uint64_t ourPreferredCodecs[ourPreferredCodecsCapacity];
            const unsigned ourPreferredCodecCount = getCodecPrefs(ourPreferredCodecs,
                ourPreferredCodecsCapacity);
            const uint64_t assignedCodec = assignCodec(capableCodecs, desiredCodec,
                preferredCodecs, preferredCodecCount, 
                getSupportedCodecs(),
                ourPreferredCodecs, ourPreferredCodecCount);

            _log.info("Call target %s capable/desired/assigned CODEC %016llX/%016llX/%016llX", 
                targetNumber.c_str(),
                (unsigned long long)capableCodecs, (unsigned long long)desiredCodec, 
                (unsigned long long)assignedCodec);

            // At this point we allocate a call. But keep in mind that the caller hasn't
            // necessarily been fully authenticated yet!
            //
            // TODO: This is not a good design. An unauthenticated caller shouldn't be 
            // consuming any resources. Need to rework this a bit.

            int callIx = _allocateCallIx();
            if (callIx == -1) {
                _log.error("No calls available, ignoring");
                _sendREJECT(destCallId, peerAddr, "No calls available");
                return;
            }

            assert((unsigned)callIx < _maxCalls);
            Call& call = _calls[callIx];

            call.reset();
            call.side = Call::Side::SIDE_CALLED;
            call.trusted = false;
            call.localCallId = _localCallIdCounter++;
            call.remoteCallId = frame.getSourceCallId();
            // Leave some space so that the elapsed time never becomes negative
            call.localStartMs = _clock.time() - AUDIO_TICK_MS;
            // For Asterisk/Ampersand nodes the message after NEW will have a
            // sequence number of 1. 
            call.expectedInSeqNo = 1;
            call.remoteNumber = callingNumber;
            // Which of our nodes was called (several can share the port)
            call.localNumber = targetNumber;
            call.callUser = callingUser;
            call.callingName = callingName;
            call.trunkChannel = trunkChannel;
            call.trunk = !_trunkUser.empty() && !_trunkSecret.empty() && callingUser == _trunkUser.c_str();
            if (isLocalUser) {
                call.localUser = true;
                call.localUserIdentity = localIdentity.c_str();
                call.password = localUser.secret.c_str();
            }
            // A node can have its own authentication mode (AMP_NODE<n>_AUTHMODE), a
            // back door number its node's
            {
                const std::string called = targetNumber.c_str();
                auto bd = _backdoorOf.find(called);
                call.backdoor = bd != _backdoorOf.end();
                auto m = _nodeAuth.find(call.backdoor ? bd->second : called);
                const int mode = m == _nodeAuth.end() ? 0 : m->second;
                call.authRequired = mode == 1 ? false : mode == 2 ? true : _authenticationRequired;
                call.authChecked = mode == 1 ? false : mode == 2 ? true : _authenticationChecked;
            }
            if (isAppCall) {
                call.appClient = true;
                // The app doesn't have a node number. Until it is validated 
                // we don't know who this is.
                call.remoteNumber = "app";
                strcpyLimited(call.appAuthToken, appAuthToken, sizeof(call.appAuthToken));
                strcpyLimited(call.appAuthCallsign, appAuthCallsign, sizeof(call.appAuthCallsign));
            }
            // Move the entire address in for use when sending out messages
            memcpy(&call.peerAddr, &peerAddr, getIPAddrSize(peerAddr));
            // Schedule the ping out
            call.lastLagrqMs = _clock.time();
            call.lastFrameRxMs = _clock.time();
            call.codec = (CODECType)assignedCodec;

            // Explicit ACK for the NEW
            _sendACK(0, call);

            // At this point we need to decide how to deal with authentication. There
            // are a few cases:
            //
            // 1. If the node is "open" then we skip authentication complete.
            // 2. If the node requires authentication then:
            //   a. If the user has requested public authentication (ie USERNAME=radio)
            //      then we go down the path of either a public-key authentication or a 
            //      source-IP address authentication.
            //   b. If the user has requested private authentication (ie USERNAME!=radio)
            //      then we perform a local authentication.

            // Trunks between hubs always log in with the trunk secret
            const bool spoke = std::find(_trunkSpokes.begin(), _trunkSpokes.end(), 
                std::string(callingNumber.c_str())) != _trunkSpokes.end();
            if (call.trunkChannel && !call.trunk) {
                _log.info("Channel call from %s without the trunk login, rejected", callingNumber.c_str());
                _sendREJECT(destCallId, peerAddr, "Authentication failed");
                call.reset();
            }
            else if (call.trunkChannel && (!_acceptTrunkChannels || !spoke)) {
                _log.info("Channel call from %s rejected: %s", callingNumber.c_str(), 
                    !_acceptTrunkChannels ? "this hub isn't a core" : "not one of AMP_TRUNK_SPOKES");
                _sendREJECT(destCallId, peerAddr, !_acceptTrunkChannels ? "Not a core hub" : "Not a spoke");
                call.reset();
            }
            else if (call.trunk) {
                _log.info("Trunk call from %s%s", callingNumber.c_str(), 
                    call.trunkChannel ? (" for channel " + std::to_string(call.trunkChannel)).c_str() : "");
                call.password = _trunkSecret.c_str();
                _sendMD5AuthReq(call);
            }
            // A local user always gives its secret (whatever the node's mode)
            else if (call.localUser) {
                _log.info("Local user %s (%s): checking its secret", callingUser.c_str(),
                    call.localUserIdentity.c_str());
                _sendMD5AuthReq(call);
            }
            else if (call.appClient) {
                // Apps always go through the ASL002 flow (the same as an ASL3
                // node). The first step is MD5 with the well-known secret.
                _log.info("Using app authentication");
                call.password = APPAUTH_SECRET;
                _sendMD5AuthReq(call);
            }
            // This machine's own nodes, linked to each other over the loopback
            // (ex: EchoLink's node and the conference): they are who they say
            else if (_isLoopback(peerAddr) && _nodeLines.count(callingNumber.c_str())) {
                _log.info("Call from %s, a node of this program (the loopback)", callingNumber.c_str());
                call.setState(Call::State::STATE_CALLER_VALIDATED);
                call.isRegistered = true;
                call.active = true;
            }
            // A private node (rpt.conf's [nodes]): it is let in from its own host
            else if (_privateNodes && _privateNodes->has(callingNumber.c_str())) {
                char ip[64];
                formatIPAddr(peerAddr, ip, sizeof(ip));
                if (_privateNodes->fromAddress(callingNumber.c_str(), ip)) {
                    _log.info("Call from private node %s at %s", callingNumber.c_str(), ip);
                    call.setState(Call::State::STATE_CALLER_VALIDATED);
                    call.isRegistered = true;
                    call.active = true;
                } else if (call.authRequired) {
                    _log.info("Call from private node %s rejected: %s isn't its address", 
                        callingNumber.c_str(), ip);
                    _sendREJECT(destCallId, peerAddr, "Authentication failed");
                    call.reset();
                } else {
                    _log.info("Call from private node %s at %s (not its address, not required)",
                        callingNumber.c_str(), ip);
                    call.setState(Call::State::STATE_CALLER_VALIDATED);
                    call.active = true;
                }
            }
            else if (!call.authRequired && !call.authChecked) {
                _log.info("No authentication");
                call.setState(Call::State::STATE_CALLER_VALIDATED);
                // Needed so that the call is progressed (ACCEPT sent). The 
                // other authentication paths do this as well.
                call.active = true;
            }
            else {
                // Look for the public authentication case
                if (call.callUser == "radio") {
                   _log.info("Using public authentication");
                    if (!callingName.empty()) {
                        call.setState(Call::State::STATE_AUTH_REQUESTED_0a);
                        call.active = true;
                    } else {
                        call.setState(Call::State::STATE_AUTH_REQUESTED_0c);
                        call.active = true;
                    }
                }
                // Use the private authentication 
                else if (_locAuth) {

                    _log.info("Using private authentication for user %s", callingUser.c_str());

                    // Authenticator is the shared secret in this case
                    call.password = _locAuth->getSecret(targetNumber.c_str(),
                        callingUser.c_str());
                    if (!call.password.empty()) {
                        _sendMD5AuthReq(call);
                    }
                    else {
                        _log.info("Node/user %s/%s not found", 
                            targetNumber.c_str(), callingUser.c_str());
                        _sendREJECT(destCallId, peerAddr, "Authentication failed");
                    }
                }
                // No authentication possible
                else {
                    _log.info("No authentication method for user %s", callingUser.c_str());
                    _sendREJECT(destCallId, peerAddr, "Authentication failed");
                }
            }
        }
        // Per the specification, we should respond to POKEs with PONGs. 
        // See RFC 5456 Section 6.7.1
        // https://datatracker.ietf.org/doc/html/rfc5456#section-6.7.1
        //
        // WARNING: This is a completely untrusted operation!
        else if (frame.isTypeClass(FrameType::IAX2_TYPE_IAX, 
            IAXSubclass::IAX2_SUBCLASS_IAX_POKE)) {
            
            // We've made an extention to the POKE protocol here so that
            // this feature can be used to help with firewall/CGNAT mitigation.
            // If the POKE message contains a target address then the POKE
            // is essentially forwarded on to another node.
            char target[129];
            if (_supportDirectedPoke &&
                frame.getIE_str(IEType::IAX2_IE_TARGET_ADDR, target, 129)) {
                //_log.info("POKE had target address [%s]", target);
                sockaddr_storage poke2Addr;
                int parseRc = parseIPAddrAndPort(target, poke2Addr);
                if (parseRc == 0) {

                    IAX2FrameFull poke2;
                    poke2.setHeader(
                        // Call IDs unused
                        0, 0,
                        // Keep passing through same time (for diagnostics)
                        frame.getTimeStamp(), 
                        // SEQ UNUSED
                        0, 0, 
                        FrameType::IAX2_TYPE_IAX, 
                        IAXSubclass::IAX2_SUBCLASS_IAX_POKE);
                    
                    // The node that originated the POKE gets set as the
                    // return address.
                    char sourceAddrAndPort[128];
                    formatIPAddrAndPort(peerAddr, sourceAddrAndPort, 128);
                    poke2.addIE_str(IEType::IAX2_IE_TARGET_ADDR2, sourceAddrAndPort);

                    _sendFrameToPeer(poke2, (const sockaddr&)poke2Addr);
                }
                else {
                    _log.info("Ignoring directed POKE, unable to parse target");
                }
            }

            // If there is no target address then we create a PONG response 
            // and send it back to the peer.
            else {

                // Only a POKE that was forwarded to us (it has a "target address 2")
                // gets the extensions below.
                char target2[129];
                const bool forwarded = 
                    frame.getIE_str(IEType::IAX2_IE_TARGET_ADDR2, target2, 129);

                // Respond back per the specification, the same as Asterisk: the 
                // caller's call ID comes back to it and there is nothing after the
                // header. (Transceive, the Mac app, only takes a PONG of exactly 12
                // bytes. With anything else a node can't be called.)
                IAX2FrameFull pong;
                pong.setHeader(
                    forwarded ? 0 : 1, forwarded ? 0 : frame.getSourceCallId(),
                    // Echo back time 
                    frame.getTimeStamp(), 
                    0, forwarded ? 0 : 1, 
                    FrameType::IAX2_TYPE_IAX, 
                    IAXSubclass::IAX2_SUBCLASS_IAX_PONG);
                
                if (forwarded) {
                    // Send back the "apparent address" to help the peer figure 
                    // out how they are perceived to the outside world.
                    //
                    // We're not using the RFC-defined format for this IE.
                    // See https://datatracker.ietf.org/doc/html/rfc5456#section-8.6.17 for
                    // notes on the format of the APPARENT ADDR information element.
                    // Instead, we are doing ADDR:PORT as a string.
                    //
                    // NOTE: The use of this IE in the PONG message is not in the RFC but
                    // we are adding it as part of the firewall/CGNAT mitigation strategy.
                    char sourceAddrAndPort[128];
                    formatIPAddrAndPort(peerAddr, sourceAddrAndPort, 128);
                    pong.addIE_str(IEType::IAX2_IE_APPARENT_ADDR, sourceAddrAndPort);

                    // The "target address 2" becomes the target address of the 
                    // PONG: the address of the original POKE requestor. This has 
                    // the effect of forwarding the PONG another hop.
                    //_log.info("POKE had target address 2 [%s]", target2);
                    pong.addIE_str(IEType::IAX2_IE_TARGET_ADDR, target2);
                }

                _sendFrameToPeer(pong, peerAddr);
            }
        }

        // We've made an extension to the IAX2 protocol to allow PONG messages
        // to be forwarded.
        else if (frame.isTypeClass(FrameType::IAX2_TYPE_IAX, 
            IAXSubclass::IAX2_SUBCLASS_IAX_PONG)) {

            // We've made an extension to the PONG protocol to help with firewall/
            // CGNAT traversal. If the POKE message has a target address then we
            // just forward it along.
            char target[129];
            if (_supportDirectedPoke &&
                frame.getIE_str(IEType::IAX2_IE_TARGET_ADDR, target, 129)) {

                _log.info("PONG had target address [%s]", target);

                sockaddr_storage pong2Addr;
                int parseRc = parseIPAddrAndPort(target, pong2Addr);
                if (parseRc == 0) {

                    IAX2FrameFull pong2;
                    pong2.setHeader(
                        // Call IDs unused
                        0, 0,
                        // Echo back time 
                        frame.getTimeStamp(), 
                        // SEQ UNUSED
                        0, 0, 
                        FrameType::IAX2_TYPE_IAX, 
                        IAXSubclass::IAX2_SUBCLASS_IAX_PONG);

                    // If the PONG has an apparent address, copy it and forward.
                    // NOTE: We are using a string format of APPARENT_ADDR.
                    char apparentAddrBuf[65];
                    if (frame.getIE_str(IEType::IAX2_IE_APPARENT_ADDR,
                        apparentAddrBuf, 65)) { 
                        pong2.addIE_str(IEType::IAX2_IE_APPARENT_ADDR, 
                            apparentAddrBuf);
                    }

                    _sendFrameToPeer(pong2, (const sockaddr&)pong2Addr);
                }
                else {
                    _log.info("Ignoring directed PONG, unable to parse target");
                }
            }
        }
        // There are no other message types that are allowed without a valid 
        // destination call ID
        else {
            return;
        }
    }
    
    // Peer is claiming that this is an active call, perform some additional 
    // validation to find out if we trust the message.
    else {

        // Figure out which call this frame potentially belongs to (if any)
        bool recognizedCall = false;        
        unsigned recognizedCallIx = 0;

        for (unsigned i = 0; i < _maxCalls; i++) {
            const Call& call = _calls[i];
            if (call.active && call.localCallId == destCallId) {
                recognizedCall = true;
                recognizedCallIx = i;
                break;
            }
        }

        if (!recognizedCall) {
            _invalidCallPacketCounter++;
            if (_trace)
                _log.info("Call not recognized %d/%d, ignoring", frame.getSourceCallId(), destCallId);
            // Like Asterisk, tell the peer that there is no such call (ex: we 
            // restarted), so that it hangs up rather than waiting for its 
            // call to time out. Not for the frames that end a call.
            const bool ending = frame.getType() == FrameType::IAX2_TYPE_IAX &&
                (frame.getSubclass() == IAXSubclass::IAX2_SUBCLASS_IAX_INVAL ||
                 frame.getSubclass() == IAXSubclass::IAX2_SUBCLASS_IAX_ACK ||
                 frame.getSubclass() == IAXSubclass::IAX2_SUBCLASS_IAX_HANGUP);
            if (!ending && frame.getSourceCallId() != 0) {
                IAX2FrameFull inval;
                inval.setHeader(destCallId, frame.getSourceCallId(), frame.getTimeStamp(),
                    frame.getISeqNo(), frame.getOSeqNo() + 1, FrameType::IAX2_TYPE_IAX, 
                    IAXSubclass::IAX2_SUBCLASS_IAX_INVAL);
                _sendFrameToPeer(inval, peerAddr);
            }
            return;
        }

        assert(recognizedCallIx < _maxCalls);
        Call& untrustedCall = _calls[recognizedCallIx];

        // Validation check - make sure the source IP is still right. 
        if (!untrustedCall.isPeerAddr(peerAddr)) {
            _invalidCallPacketCounter++;
            _log.info("Call %u address invalid", destCallId);
            // Just ignore, don't change state in case this is a DOS attack
            return;
        }

        // The peer doesn't know this call (ex: it restarted): it's over
        if (frame.isTypeClass(FrameType::IAX2_TYPE_IAX, IAXSubclass::IAX2_SUBCLASS_IAX_INVAL) &&
            untrustedCall.state != Call::State::STATE_TERMINATE_REQUESTED) {
            _log.info("Call %u got INVAL, the peer doesn't have it any more", destCallId);
            untrustedCall.setState(Call::State::STATE_TERMINATE_REQUESTED);
            return;
        }

        if (untrustedCall.side == Call::Side::SIDE_CALLER) {
            // Look for the challenge case
            if (frame.isTypeClass(FrameType::IAX2_TYPE_IAX, IAXSubclass::IAX2_SUBCLASS_IAX_CALLTOKEN)) {
                _log.info("Call %u got CALLTOKEN challenge", destCallId);
                char token[65];
                if (!frame.getIE_str(54, token, 65) || token[0] == 0) {
                    _log.error("Unable to get challenge token");
                    return;
                }
                // Save the token for the NEW retry
                untrustedCall.calltoken = token;
                // Go back to the beginning and send a NEW again.
                untrustedCall.setState(Call::State::STATE_INITIATION_REQUESTED);
                return;   
            }
            // Look for the cases where we should be locking in the peer's call ID
            else if (frame.isTypeClass(FrameType::IAX2_TYPE_IAX, IAXSubclass::IAX2_SUBCLASS_IAX_ACCEPT) ||
                frame.isTypeClass(FrameType::IAX2_TYPE_IAX, IAXSubclass::IAX2_SUBCLASS_IAX_AUTHREQ)) {
                // Lock in the remote call ID
                untrustedCall.remoteCallId = frame.getSourceCallId();  
                untrustedCall.trusted = true;    
            }
        }

        // Look for the completion of an AUTHREQ/AUTHREP cycle
        else if (untrustedCall.side == Call::Side::SIDE_CALLED) {
            if (untrustedCall.state == Call::State::STATE_AUTHREP_WAIT_1 &&
                frame.isTypeClass(FrameType::IAX2_TYPE_IAX, IAXSubclass::IAX2_SUBCLASS_IAX_AUTHREP) &&
                untrustedCall.remoteCallId == frame.getSourceCallId()) {

                // Ed25519 authentication

                if (untrustedCall.authMethod == 0x08) {
                    char sigHex[129];
                    // NOTE: The getIE includes space for the null termination.
                    if (!frame.getIE_str(IEType::IAX2_IE_ED25519_RESULT, sigHex, 129) || sigHex[0] == 0) {
                        _log.error("Call %u no challenge response", destCallId);
                        return;
                    }
                    if (strlen(sigHex) != 128) {
                        _log.error("Call %u invalid challenge response", destCallId);
                        return;
                    }
                    // #### TODO ADD CHARACTER VALIDATION HERE
                    unsigned char sigBin[64];
                    asciiHexToBin(sigHex, 128, sigBin, 64);
                    // Do the actual public key validation 
                    if (_isValidEd25519Signature(sigBin, untrustedCall.authChallenge.c_str(), 
                        untrustedCall.publicKeyBin)) {
                        _log.info("Call %u good signature", destCallId);                   
                        untrustedCall.setState(Call::State::STATE_CALLER_VALIDATED);
                        untrustedCall.isRegistered = true;
                    }
                    else {
                        if (untrustedCall.authRequired) {
                            _terminateCall(untrustedCall);
                        }
                        else {
                            _log.info("Call %u bad signature, not required", destCallId);                   
                            untrustedCall.setState(Call::State::STATE_CALLER_VALIDATED);
                        }
                    }
                }
                // MD5 authentication
                else if (untrustedCall.authMethod == 0x02) {

                    char sigHex[33];
                    // NOTE: The getIE includes space for the null termination.
                    if (!frame.getIE_str(IEType::IAX2_IE_MD5_RESULT, sigHex, sizeof(sigHex)) || sigHex[0] == 0) {
                        _log.error("Call %u no challenge response", destCallId);
                        return;
                    }

                    // The caller hashes the challenge string + the secret password. Replicate
                    // this process here and then compare to see if the response is correct.
                    MD5_CTX md5Ctx;
                    MD5Init(&md5Ctx);
                    MD5Update(&md5Ctx, (unsigned char*)untrustedCall.authChallenge.c_str(), 
                        untrustedCall.authChallenge.size());
                    MD5Update(&md5Ctx, (unsigned char*)untrustedCall.password.c_str(), 
                        untrustedCall.password.size());
                    unsigned char tokenHashed[16];
                    char tokenHashedText[33];
                    MD5Final(tokenHashed, &md5Ctx);
                    MD5DigestToText(tokenHashed, tokenHashedText);

                    if (strcmp(sigHex, tokenHashedText) == 0) {
                        _log.info("Call %u good signature", destCallId);
                        if (untrustedCall.appClient) {
                            // The MD5 secret is public, the token is what matters
                            untrustedCall.setState(Call::State::STATE_APPAUTH_REQUESTED);
                        } else if (untrustedCall.localUser) {
                            // Known by its callsign from now on (like an app)
                            _log.info("Call %u is local user %s, as %s", destCallId,
                                untrustedCall.callUser.c_str(), untrustedCall.localUserIdentity.c_str());
                            untrustedCall.remoteNumber = untrustedCall.localUserIdentity;
                            untrustedCall.callingName = untrustedCall.localUserIdentity;
                            untrustedCall.setState(Call::State::STATE_CALLER_VALIDATED);
                            untrustedCall.isRegistered = true;
                        } else {
                            untrustedCall.setState(Call::State::STATE_CALLER_VALIDATED);
                            untrustedCall.isRegistered = true;
                        }
                    }
                    else {
                        // App callers and trunks must always pass (see STATE_APPAUTH_FAILED)
                        if (untrustedCall.authRequired || untrustedCall.appClient || untrustedCall.trunk ||
                            untrustedCall.localUser) {
                            _log.info("Call %u authentication failed", destCallId);
                            if (untrustedCall.appClient || untrustedCall.trunk || untrustedCall.localUser)
                                _rejectCall(untrustedCall, "Authentication failed");
                            return;
                        }
                        else {
                            _log.info("Call %u bad signature, not required", destCallId);                   
                            untrustedCall.setState(untrustedCall.appClient ?
                                Call::State::STATE_APPAUTH_REQUESTED :
                                Call::State::STATE_CALLER_VALIDATED);
                        }
                    }
                }
                else {
                    _log.error("Call %u unsupported authmethod", destCallId);
                    return;
                }

                // Normally the sequence/ACK would be handled later, but this message
                // is a special case.
                if (frame.getOSeqNo() == untrustedCall.expectedInSeqNo) {
                    untrustedCall.incrementExpectedInSeqNo();
                    if (frame.isACKRequired())
                        _sendACK(frame.getTimeStamp(), untrustedCall);
                }
                else {
                    _log.error("Call %u sequence number problem", destCallId);
                }

                return;
            }
        }

        if (!untrustedCall.trusted) {
            if (!frame.isACK()) {
                // Diagnostic messages for untrusted messages being ignored
                _log.info("Message for call %u untrusted (state %d)", destCallId, untrustedCall.state);
                char msg[128];
                snprintf(msg, 128, "<==== %s SC=%d DC=%d OS=%d IS=%d TY=%d SC=%d %s",
                    ipStr,
                    frame.getSourceCallId(), frame.getDestCallId(), 
                    frame.getOSeqNo(), frame.getISeqNo(),
                    frame.getType(), frame.getSubclass(),
                    iax2TypeDesc(frame.getType(), frame.getSubclass()));
                // Supress trace of voice frames
                if (!frame.isVOICE()) {
                    _log.infoDump(msg, potentiallyDangerousBuf, bufLen);
                }
            }
            return;
        }
        
        // At this point we have high confidence that the frame belongs to an active call.
        Call& trustedCall = untrustedCall;
        _processFullFrameInCall(frame, trustedCall, rxStampMs);
    }
}

// The reason that a peer gives with a HANGUP or a REJECT, for the log: 
// " (Call ended, code 16)", or nothing when there is none.
static std::string causeOf(const IAX2FrameFull& frame) {
    char cause[256] = { 0 };
    uint8_t code = 0;
    const bool haveCause = frame.getIE_str(IEType::IAX2_IE_CAUSE, cause, sizeof(cause)) &&
        cause[0] != 0;
    const bool haveCode = frame.getIE_raw(IEType::IAX2_IE_CAUSECODE, &code, 1) == 1;
    if (!haveCause && !haveCode)
        return "";
    std::string text = " (";
    // (it comes from outside: only plain text, and not too long)
    for (const char* c = cause; haveCause && *c != 0 && text.size() < 82; c++)
        text += *c >= 32 && *c < 127 ? *c : '?';
    if (haveCode)
        text += (haveCause ? ", code " : "code ") + std::to_string(code);
    return text + ")";
}

void LineIAX2::_processFullFrameInCall(const IAX2FrameFull& frame, Call& call, 
    uint32_t rxStampMs) {

    call.lastFrameRxMs = _clock.time();
   
    // Use every message to update our information about what the peer
    // has received and what is still in flight. This will have the 
    // side-effect of clearing things from the re-transmit buffer that 
    // were being held for possible re-transmission in the future.
    //
    // NOTE (17-Nov-2025) It appears that the PONG messages that Asterisk
    // sends back might have lower ISeqNos than expected, meaning other 
    // previous messages have acknowledge more receipts already. This 
    // condition is ignored.
    call.reTx.removeIf([this, &frame]
        (uint32_t, unsigned, const uint8_t* packet, unsigned packetLen) {
        IAX2FrameFull reTxFrame(packet, packetLen);
        bool remove = LT_MOD8(reTxFrame.getOSeqNo(), frame.getISeqNo());
        return remove;
    });

    if (frame.isACK()) {
        if (_trace)
            _log.info("Got ACK for seq %d", frame.getOSeqNo());
        return;
    }        
    
    // VNAK messages don't consume sequence numbers to take care of this
    // before checking sequence coherence.
    if (frame.isTypeClass(IAX2_TYPE_IAX, IAX2_SUBCLASS_IAX_VNAK)) {

        // From RFC section 6.9.3:
        // 
        // "On receipt of a VNAK, a peer MUST retransmit all frames with a higher sequence 
        // number than the VNAK message's iseqno."

        // A peer (app_rpt) sends a VNAK for every frame that comes after the one it 
        // is missing, and each used to resend everything from there: with a big 
        // frame missing that was tens of thousands of packets (and log lines) a 
        // second, and the hub stalled. The same VNAK is answered once per 
        // VNAK_INTERVAL_MS; that is enough, since what is resent then is in flight.
        const uint8_t want = frame.getISeqNo();
        const uint32_t nowMs = _clock.time();
        if (call.vnakRxSeen && call.vnakRxSeqNo == want && nowMs - call.vnakRxMs < VNAK_INTERVAL_MS) {
            call.vnakRxIgnored++;
            return;
        }
        call.vnakRxSeen = true;
        call.vnakRxSeqNo = want;
        call.vnakRxMs = nowMs;
        call.vnakRxAnswered++;

        bool have = false;
        unsigned resent = 0;
        call.reTx.visitAll(
            [this, targetOSeq=want, &call, &have, &resent]
            (uint32_t, unsigned, const uint8_t* packet, unsigned packetLen) {
                IAX2FrameFull reTxFrame(packet, packetLen);
                have |= reTxFrame.getOSeqNo() == targetOSeq;
                // Transmit anything sequentially >= the target sequence
                if (GE_MOD8(reTxFrame.getOSeqNo(), targetOSeq)) {
                    // Make a copy of the frame with the retransmission flag on and 
                    // the expected sequence number adjusted to match reality
                    IAX2FrameFull rf = reTxFrame;
                    rf.setRetransmit();
                    rf.setISeqNo(call.expectedInSeqNo);
                    _sendFrameToPeer(rf, (const sockaddr&)call.peerAddr);
                    resent++;
                }
            }
        );
        call.vnakRxResent += resent;

        // The frame asked for isn't kept (it didn't fit): it can't be sent again,
        // and the call ends when too much is waiting for an ACK
        if (!have && want != call.outSeqNo && !call.vnakRxMissingLogged) {
            call.vnakRxMissingLogged = true;
            _log.info("Call %u/%u: frame %d was asked for again (VNAK) and isn't kept",
                call.localCallId, call.remoteCallId, (int)want);
        }
        // (the first, then what came since, every VNAK_LOG_MS at most)
        if (call.vnakRxLogMs == 0 || nowMs - call.vnakRxLogMs >= VNAK_LOG_MS) {
            _log.info("Call %u/%u: VNAK from %d; %u answered, %u ignored, %u frame(s) sent again", 
                call.localCallId, call.remoteCallId, (int)want, call.vnakRxAnswered, 
                call.vnakRxIgnored, call.vnakRxResent);
            call.vnakRxLogMs = nowMs ? nowMs : 1;
            call.vnakRxAnswered = 0;
            call.vnakRxIgnored = 0;
            call.vnakRxResent = 0;
        }
        return;
    }

    // From IAX2 RFC Section 8.1.1:
    //
    // OSeqno
    // The 8-bit OSeqno field is the outbound stream sequence number.
    // Upon initialization of a call, its value is 0.  It increases
    // incrementally as Full Frames are sent.  When the counter
    // overflows, it silently resets to 0.

    /*
    // On 26-Feb-2026 Frank KG9M was testing with an M1KE and saw some strange
    // behavior with PING messages. The OSeqNo on the inbound PING messages 
    // appears to be zero, which can confuse the sequence number tracking. So
    // we make a special case and allow the packet in anyhow
    if (frame.getOSeqNo() == 0 && 
        frame.isTypeClass(IAX2_TYPE_IAX, IAX2_SUBCLASS_IAX_PING)) {
        // Do nothing, let the message in without a sequence number validation
    }
    */

    // Make sure the sequence number is correct. If so, move the expected 
    // sequence number forward and generate the ACK.
    if (frame.getOSeqNo() == call.expectedInSeqNo) {
        call.incrementExpectedInSeqNo();
        // Generate an ACK in most cases
        //
        // From RFC:
        // ".. and MUST return the same time-stamp it received.  This
        // time-stamp allows the originating peer to determine to which message
        // the ACK is responding.  Receipt of an ACK requires no action."
        if (frame.isACKRequired())
            _sendACK(frame.getTimeStamp(), call);
    }
    // Check for a message with a lower sequence number than expected. Presumably
    // this is a re-transmit.
    else if (LT_MOD8(frame.getOSeqNo(), call.expectedInSeqNo)) {

        // A re-transmit is a legit reason to have a low sequence number
        if (frame.isRetransmit()) {
            // The peer didn't get our ACK: ACK again with the same timestamp and 
            // no change to the expected sequence number. (Apparently it's normal 
            // for a CALLTOKEN to have the retransmit flag on.)
            if (!frame.isTypeClass(IAX2_TYPE_IAX, IAX2_SUBCLASS_IAX_CALLTOKEN) &&
                !frame.isNoACKRequired()) {
                _sendACK(frame.getTimeStamp(), call);   
                // Display to help improve the list of ack/noack cases
                if (!frame.isACKRequired()) {
                    _log.info("Sent ACK, but not sure if required: %d/%d",
                        (int)frame.getType(), (int)frame.getSubclass());
                }
            }
        }
        // This is the case where we have a low sequence that's not a re-transmit.
        else {
            _log.info("Ignoring message already acknowledged (low sequence) %d",
                (int)frame.getOSeqNo());
            call._rxSeqErrorCount++;
        }
        // NOTE: We return with no further processing since we already processed the message
        return;
    }
    // If the sequence number is high then ignore the message but ask for a 
    // fill-in of the missed number(s)
    else {
        call._rxSeqErrorCount++;

        // Send VNAK to try to get the missing messages.
        // ISeqNo will provide the starting point of the gap (i.e. vnak.iseqno = 
        // call.expectedInSeqNo)
        //
        // One VNAK per gap, repeated only every VNAK_INTERVAL_MS while the gap
        // lasts (in case it was lost). Every frame that arrives past a gap 
        // used to get its own VNAK, and a peer resends everything from the 
        // gap on each one: a peer that couldn't get the missing frame through 
        // (ex: a 48K linear frame, which is IP-fragmented, on a network that 
        // drops fragments) was driven into tens of thousands of packets a 
        // second.
        const uint32_t nowMs = _clock.time();
        if (call.vnakSent && call.vnakSeqNo == call.expectedInSeqNo &&
            nowMs - call.vnakMs < VNAK_INTERVAL_MS)
            return;
        call.vnakSent = true;
        call.vnakSeqNo = call.expectedInSeqNo;
        call.vnakMs = nowMs;

        _log.info("Call %u/%u got high sequence frame %d, expected %d, sent VNAK", 
            call.localCallId, call.remoteCallId,
            (int)frame.getOSeqNo(), (int)call.expectedInSeqNo);

        IAX2FrameFull vnakFrame;
        vnakFrame.setHeader(call.localCallId, call.remoteCallId,
            call.dispenseElapsedMs(_clock), 
            call.outSeqNo, call.expectedInSeqNo, 
            FrameType::IAX2_TYPE_IAX, IAXSubclass::IAX2_SUBCLASS_IAX_VNAK);
        
        // Send the frame in a way that doesn't go into the re-transmit buffer.
        // Also, this message does not consume an outbound sequence number.
        _sendFrameToPeer(vnakFrame, (const sockaddr&)call.peerAddr);

        return;
    }

    // Process the frame based on the type and state

    // Ignore frames for terminated calls.
    if (call.terminateInProcess()) {
        IAX2FrameFull invalFrame;
        invalFrame.setHeader(call.localCallId, call.remoteCallId, 
            call.dispenseElapsedMs(_clock), 
            call.outSeqNo, call.expectedInSeqNo, FrameType::IAX2_TYPE_IAX,
                IAXSubclass::IAX2_SUBCLASS_IAX_HANGUP);
        _sendFrameToPeer(invalFrame, call);
        return;
    }

    // AUTHREQ
    if (frame.isTypeClass(FrameType::IAX2_TYPE_IAX, IAXSubclass::IAX2_SUBCLASS_IAX_AUTHREQ)) {
        
        _log.info("Call %u got AUTHREQ challenge", call.localCallId);

        // Look at the challenge type
        uint16_t authmethod = 0;
        if (!frame.getIE_uint16(IEType::IAX2_IE_AUTHMETHODS, &authmethod)) {
            _log.error("Call %u unable to get AUTHMETHOD", call.localCallId);
            return;
        }

        // Pull out the challenge token, leaving room for a null-termination
        char challenge[33];
        if (!frame.getIE_str(IEType::IAX2_IE_CHALLENGE, challenge, sizeof(challenge)) || 
            challenge[0] == 0) {
            _log.error("Unable to get challenge token");
            return;
        }

        // NOTE: We are assuming the 0x08 bit signifies ED25519 method (not in the official
        // RFC document)
        if (authmethod & 0x08) {
            if (_privateKeyHex[0] != 0) {

                // Sign the challenge token using our private key
                unsigned char sig[64];
                _signEd25519(sig, challenge, _privateKeyHex);
                char sigHex[129];
                binToAsciiHex(sig, 64, sigHex, 128);
                sigHex[128] = 0;

                // Make the AUTHREP response
                IAX2FrameFull authrepFrame;
                authrepFrame.setHeader(call.localCallId, call.remoteCallId, 
                    call.dispenseElapsedMs(_clock), 
                    call.outSeqNo, call.expectedInSeqNo, 
                    FrameType::IAX2_TYPE_IAX, IAXSubclass::IAX2_SUBCLASS_IAX_AUTHREP);
                authrepFrame.addIE_str(IEType::IAX2_IE_ED25519_RESULT, sigHex, 128);

                _sendFrameToPeer(authrepFrame, call);
            }
            else {
                _log.error("No private key available");
                // Since we didn't respond to the AUTHREQ this call is stuck and will
                // eventually be timed out.
                return;
            }
        }
        else if (authmethod & 0x02) {

            // The caller hashes the challenge string + the secret password.
            MD5_CTX md5Ctx;
            MD5Init(&md5Ctx);
            MD5Update(&md5Ctx, (unsigned char*)challenge, strlen(challenge)); 
            MD5Update(&md5Ctx, (unsigned char*)call.password.c_str(), call.password.size());
            unsigned char tokenHashed[16];
            char tokenHashedText[33];
            MD5Final(tokenHashed, &md5Ctx);
            MD5DigestToText(tokenHashed, tokenHashedText);

            // Make the AUTHREP response
            IAX2FrameFull authrepFrame;
            authrepFrame.setHeader(call.localCallId, call.remoteCallId, 
                call.dispenseElapsedMs(_clock), 
                call.outSeqNo, call.expectedInSeqNo, 
                FrameType::IAX2_TYPE_IAX, IAXSubclass::IAX2_SUBCLASS_IAX_AUTHREP);
            authrepFrame.addIE_str(IEType::IAX2_IE_MD5_RESULT, tokenHashedText);

            _sendFrameToPeer(authrepFrame, call);
        }
        else {
            _log.error("Call %u unsupported AUTHMETHOD", call.localCallId);
        }
    } 
    // REJECT
    else if (frame.getType() == 6 && frame.getSubclass() == 6) {
        _log.info("Call %u got REJECT%s", call.localCallId, causeOf(frame).c_str());
        _hangupCall(call);
    } 
    // ACCEPT (i.e. we are the caller)
    else if (frame.isACCEPT()) {

        _log.info("Call %u got ACCEPT t=%u", call.localCallId, call.localElapsedMs(_clock)); 

        // Since the elapsed time is reset with NEW, the ACCEPT time should
        // represent the round-trip network latency. One-way is half.
        call.setNetworkDelayEstimate(call.localElapsedMs(_clock) / 2, true);

        // Pull out the CODEC assignment
        uint64_t codec;
        if (!_getCodecIE(frame, IEType::IAX2_IE_FORMAT_WIDE, 
                IEType::IAX2_IE_FORMAT, &codec)) {
            _log.error("Unable to get assigned CODEC");
            _hangupCall(call);
            return;
        } 
        else {
            if (isCodecSupported((CODECType)codec)) {
                call.codec = (CODECType)codec;
                _log.info("CODEC assigned %016llX", (unsigned long long)call.codec);
            } else {
                _log.error("Unsupported CODEC assigned");
                _hangupCall(call);
                return;
            }
        }

        // There are a few text messages that need to be sent 
        // at the beginning of a call. I don't know exactly
        // what these mean.

        IAX2FrameFull respFrame1;
        respFrame1.setHeader(call.localCallId, call.remoteCallId, 
            call.dispenseElapsedMs(_clock), 
            call.outSeqNo, call.expectedInSeqNo, FrameType::IAX2_TYPE_TEXT, 0);
        char strmsg[256];
        snprintf(strmsg, sizeof(strmsg), "T %s COMPLETE", call.localNumber.c_str());
        // NOTE: INCLUDING NULL!
        respFrame1.setBody((const uint8_t*)strmsg, strlen(strmsg) + 1);
        _sendFrameToPeer(respFrame1, call);

        IAX2FrameFull respFrame3;
        respFrame3.setHeader(call.localCallId, call.remoteCallId, 
            call.dispenseElapsedMs(_clock), 
            call.outSeqNo, call.expectedInSeqNo, FrameType::IAX2_TYPE_TEXT, 0);
        snprintf(strmsg, sizeof(strmsg), "T %s CONNECTED,%s,%s", 
            call.localNumber.c_str(), call.localNumber.c_str(),
            call.remoteNumber.c_str());
        // NOTE: INCLUDING NULL!
        respFrame3.setBody((const uint8_t*)strmsg, strlen(strmsg) + 1);
        _sendFrameToPeer(respFrame3, call);

        call.setState(Call::State::STATE_LINKED);

        // Generate an internal message to announce the new call
        PayloadCallStart payload;
        payload.codec = call.codec;
        payload.startMs = call.localStartMs;
        strcpyLimited(payload.localNumber, call.localNumber.c_str(), sizeof(payload.localNumber));
        strcpyLimited(payload.remoteNumber, call.remoteNumber.c_str(), sizeof(payload.remoteNumber));
        payload.originated = true;
        _peerInfo(call, payload);
        MessageWrapper msg(Message::Type::SIGNAL, Message::SignalType::CALL_START, 
            sizeof(payload), (const uint8_t*)&payload, 0, rxStampMs);
        msg.setSource(_busId, call.localCallId);
        msg.setDest(_destLineFor(call), Message::UNKNOWN_CALL_ID);
        _bus.consume(msg);
        _linkTold(call, true);
    }
    // ANSWER
    else if (frame.getType() == FrameType::IAX2_TYPE_CONTROL && 
             frame.getSubclass() == ControlSubclass::IAX2_SUBCLASS_CONTROL_ANSWER) {
        
        //_log.info("Call %u got ANSWER", call.localCallId);            

        if (call.side == Call::Side::SIDE_CALLER) {
            if (call.state == Call::State::STATE_LINKED)
                call.setState(Call::State::STATE_UP);
            else 
                _log.info("State unexpected");
        }
    }
    // STOP_SOUNDS
    else if (frame.getType() == FrameType::IAX2_TYPE_CONTROL && frame.getSubclass() == 255) {
        //_log.info("Call %u got STOP_SOUNDS", call.localCallId);
    }
    // KEY
    else if (frame.getType() == FrameType::IAX2_TYPE_CONTROL && frame.getSubclass() == 12) {
        //_log.info("Call %u got KEY", call.localCallId);            
    }
    // UNKEY
    else if (frame.getType() == FrameType::IAX2_TYPE_CONTROL && 
             frame.getSubclass() == ControlSubclass::IAX2_SUBCLASS_CONTROL_UNKEY) {
        
        MessageEmpty unkeyMsg(Message::Type::SIGNAL, Message::SignalType::RADIO_UNKEY, 
            frame.getTimeStamp(), rxStampMs);
        unkeyMsg.setSource(_busId, call.localCallId);
        unkeyMsg.setDest(_destLineFor(call), Message::UNKNOWN_CALL_ID);
        _bus.consume(unkeyMsg);

        //_traceLog.info("UNK", frame.getTimeStamp());
    }
    // LAGRQ
    // 6.7.4.  LAGRQ Lag Request Message
    // A LAGRQ is a lag request.  It is sent to determine the lag between
    // two IAX endpoints, including the amount of time used to process a
    // frame through a jitter buffer (if any).  It requires a clock-based
    // time-stamp, and MUST be answered with a LAGRP, which MUST echo the
    // LAGRQ's time-stamp.  The lag between the two peers can be computed on
    // the peer sending the LAGRQ by comparing the time-stamp of the LAGRQ
    // and the time the LAGRP was received.
    // This message does not require any IEs.
    else if (frame.isTypeClass(IAX2_TYPE_IAX, IAX2_SUBCLASS_IAX_LAGRQ)) {
        IAX2FrameFull respFrame;
        respFrame.setHeader(call.localCallId, call.remoteCallId, 
            // In this case we echo back the timestamp that we got.
            // In reality this was supposed to have been passed
            // through the jitter buffer.
            frame.getTimeStamp(), 
            call.outSeqNo, call.expectedInSeqNo, 6, 0x0c);
        _sendFrameToPeer(respFrame, call);
    }
    // LAGRP
    // 6.7.5.  LAGRP Lag Response Message
    // A LAGRP is a lag reply, sent in response to a LAGRQ message.  It MUST
    // send the same time-stamp it received in the LAGRQ after passing the
    // received frame through any jitter buffer the peer has configured.
    // This message does not require any IEs.
    else if (frame.isTypeClass(6, 0x0c)) {
        call.lastLagMs = call.localElapsedMs(_clock) - frame.getTimeStamp();
    }
    // PING - response with PONG
    else if (frame.isTypeClass(FrameType::IAX2_TYPE_IAX, IAXSubclass::IAX2_SUBCLASS_IAX_PING)) {

        // 6.7.3.  PONG Response Message
        //
        // A PONG message is a response to a PING or a POKE.  It acknowledges
        // the connection.  The receiver uses the time-stamp of the received
        // PING or POKE and its times to determine the Round Trip Time of the
        // connection.  Several receiver report IEs MAY be included with a PONG,
        // including received jitter, received frames, delay, and dropped
        // frames.  Receipt of a PONG requires an ACK.
        //
        // This message does not require any IEs.

        IAX2FrameFull respFrame;
        respFrame.setHeader(call.localCallId, call.remoteCallId, 
            // Echo TS back
            frame.getTimeStamp(),
            call.outSeqNo, call.expectedInSeqNo, 
                FrameType::IAX2_TYPE_IAX, IAXSubclass::IAX2_SUBCLASS_IAX_PONG);
        _sendFrameToPeer(respFrame, call);
    }
    // PONG
    else if (frame.isTypeClass(FrameType::IAX2_TYPE_IAX, IAXSubclass::IAX2_SUBCLASS_IAX_PONG)) {

        call.lastPingTimeMs = _clock.time() - call.lastPingSentMs;

        // Eliminate gross outliers, smooth out the delays a bit
        if (call.lastPingTimeMs < 500) {
            call.pingCount++;
            // Assume the one-way delay is half the round-trip ping.
            call.setNetworkDelayEstimate(call.lastPingTimeMs / 2, call.pingCount == 1);
        }
    }
    // VOICE
    else if (frame.isVOICE()) {
        
        _log.info("Call %u got VOICE", call.localCallId);

        // Make a voice message from the network frame content and 
        // pass it to the consumers.
        // The audio starts after the 12-byte full frame header
        const unsigned payloadLen = frame.size() - 12;
        bool goodVoice = false;
        if (maxVoiceFrameSize(call.codec) > 0) {
            if (isValidVoiceFrameSize(call.codec, payloadLen)) {
                goodVoice = true;
            } else {
                _log.info("Voice frame size error %u", payloadLen);
            }
        } else {
            _log.error("Unsupported CODEC");
        }

        if (goodVoice) {
            // #### TODO: NEED TO GET THE RIGHT TIMESTAMP!
            // #### TODO: NEED TO GET THE RIGHT TIMESTAMP!
            // #### TODO: NEED TO GET THE RIGHT TIMESTAMP!
            // The actual length is used since some CODECs (ex: Opus) 
            // are variable-size
            MessageWrapper voiceMsg(Message::Type::AUDIO, call.codec,
                payloadLen, frame.buf() + 12, frame.getTimeStamp(), rxStampMs);
            voiceMsg.setSource(_busId, call.localCallId);
            voiceMsg.setDest(_destLineFor(call), Message::UNKNOWN_CALL_ID);
            _bus.consume(voiceMsg);
        }

        call.lastRxVoiceFrameMs = _clock.timeUs() / 1000;
        // #### TODO: IGNORED PACKET COUNT
    }
    // TEXT
    else if (frame.isTypeClass(FrameType::IAX2_TYPE_TEXT, 0)) {

        // Truncate/null-terminate the text
        char textMessage[MAX_TEXT_MESSAGE_SIZE];
        unsigned len = min((unsigned)(sizeof(textMessage) - 1), (frame.size() - 12));
        memcpy(textMessage, (const char*)frame.buf() + 12, len);
        textMessage[len] = 0;

        if (len == 0) {
            // Do nothing
        }
        // Not sure what this means, but following the rule of sending back
        // the same message.
        else if (strcmp(textMessage, "!NEWKEY1!") == 0) {
            IAX2FrameFull respFrame0;
            respFrame0.setHeader(call.localCallId, call.remoteCallId, 
                call.dispenseElapsedMs(_clock), 
                call.outSeqNo, call.expectedInSeqNo, FrameType::IAX2_TYPE_TEXT, 0);
            // NOTE: INCLUDING NULL!
            respFrame0.setBody((const uint8_t*)"!NEWKEY1!", 10);
            _sendFrameToPeer(respFrame0, call);
        }
        else if (strcmp(textMessage, "!!DISCONNECT!!") == 0) {
            _log.info("Call %u got forced disconnect", call.localCallId);
        }
        // 27-Jan-2026 Bruce saw this alternate method of sending DTMF
        // commands while testing on IaxRtp (Windows softphone).
        else if (textMessage[0] == 'D') {
            // Tokenize
            unsigned spaceCount = 0;
            unsigned i = 0;
            for (; i < strlen(textMessage) && spaceCount < 4; i++)
                if (textMessage[i] == ' ') 
                    spaceCount++;
            // The pointer should end up on top of the DTMF symbol
            if (textMessage[i] != 0) {
                char symbol = textMessage[i];
                _log.info("Call %u DTMF Press %c", call.localCallId, symbol);
                PayloadDtmfPress payload;
                payload.symbol = symbol;
                MessageWrapper msg(Message::Type::SIGNAL, Message::SignalType::DTMF_PRESS, 
                    sizeof(payload), (const uint8_t*)&payload, 0, _clock.time());
                msg.setSource(_busId, call.localCallId);
                msg.setDest(_destLineFor(call), Message::UNKNOWN_CALL_ID);
                _bus.consume(msg);
            }
        } 
        // The "T" messages contain telemetry
        // T <NODE_NB> <CMD>,<PARAMS>
        //   NODE_NB Node sending message
        //   CMD Telemetry command ALLCAPS
        //   PARAMS Optional comma separated list of command specific parameters
        //
        // Specifics about some commands:
        //  
        // T <NODE_NB> STATUS,<NODE_1>,0,<NODE_LIST>
        //   NODE_NB Node sending message
        //   NODE_1 Node reporting status
        //   0 Unknown
        //   NODE_LIST List of nodes connected to NODE_1. Each node number is 
        //   prefixed by a connection mode as follow:
        //       T Transceive mode, send and receive audio
        //       R Receive audio only
        //       C Connection is pending
        //
        // T <NODE_NB> CONNECTED,<NODE_1>,<NODE_2>
        //   NODE_NB Node sending message
        //   NODE_1 Node initiating connection
        //   NODE_2 Other node connected to
        //
        // T <NODE_NB> REMALREADY
        //
        //   Removed Already Connected. Remote node is already part of the network. 
        //   Note that it could be a direct connection or it could be the node is 
        //   connected via other nodes.
        //
        // T <NODE_NB> CONNFAIL,<REMOTE_NODE_NB>
        //
        //   Connection Failed. Remote node can't be connected to.
        //
        // T <NODE_NB> STATS_VERSION,161.327
        // 
        // T <NODE_NB> TALKERID,NAME
        //
        //   (Ampersand extension)
        //   This message is used to identify the active talker on the 
        //   designated node. 
        //   NODE_NNB Node sending the message
        //   NAME Arbitrary text, but should be a callsign and name, only
        //   the first 32 characters are used.
        //
        else if (textMessage[0] == 'T') {

            const unsigned cmdCapacity = 17;
            char cmd[cmdCapacity] = { 0 };
            unsigned cmdLen = 0;
            const unsigned paramsCapacity = 65;
            char params[paramsCapacity] = { 0 };
            unsigned paramsLen = 0;

            int state = 0;
            for (unsigned i = 0; i < strlen(textMessage); i++) {
                char c = textMessage[i];
                if (state == 0) {
                    if (c == ' ')
                        state = 1;
                } else if (state == 1) {
                    if (c == ' ')
                        state = 2;
                } else if (state == 2) {
                    if (c == ',') {
                        cmd[cmdLen] = 0;
                        state = 3;
                    } else {
                        // Always leave space for the null
                        if (cmdLen < cmdCapacity - 1)
                            cmd[cmdLen++] = c;
                    }
                } else if (state == 3) {
                    // Always leave space for the null
                    if (paramsLen < paramsCapacity - 1)
                        params[paramsLen++] = c;
                }
            }
            params[paramsLen] = 0;

            if (strcmp(cmd,"TALKERID") == 0) {
                //_log.info("Talker ID from %s: [%s]", call.remoteNumber.c_str(), 
                //    params);
                MessageWrapper msg(Message::Type::SIGNAL, Message::SignalType::CALL_TALKERID, 
                    // Include the null
                    paramsLen + 1, (const uint8_t*)params, 
                    0, _clock.time());
                msg.setSource(_busId, call.localCallId);
                msg.setDest(_destLineFor(call), Message::UNKNOWN_CALL_ID);
                _bus.consume(msg);
            }
            else if (strcmp(cmd, "CONNECTED") == 0 || strcmp(cmd, "REMDISC") == 0) {
                const char* news = textMessage + 2;
                MessageWrapper msg(Message::Type::SIGNAL, Message::SignalType::LINK_NEWS, 
                    strlen(news) + 1, (const uint8_t*)news, 0, _clock.time());
                msg.setSource(_busId, call.localCallId);
                msg.setDest(_destLineFor(call), Message::UNKNOWN_CALL_ID);
                _bus.consume(msg);
                _sendTelemetry(call, textMessage);
            }
            else {
                //_log.infoDump("Telemetry", frame.buf(), frame.size());
            }
        } 
        // Between Ampersand hubs on a trunk: "A <node> <rest>" goes up to the bridge
        else if (textMessage[0] == 'A' && textMessage[1] == ' ' && call.trunk) {
            MessageWrapper msg(Message::Type::SIGNAL, Message::SignalType::CALL_TEXT, 
                strlen(textMessage) + 1, (const uint8_t*)textMessage, 0, _clock.time());
            msg.setSource(_busId, call.localCallId);
            msg.setDest(_destLineFor(call), Message::UNKNOWN_CALL_ID);
            _bus.consume(msg);
        }
        // M <FROM> <TO> <TEXT>: a text message (app_rpt's "rpt sendtext" and "rpt sendall")
        else if (textMessage[0] == 'M' && textMessage[1] == ' ') {
            MessageWrapper msg(Message::Type::SIGNAL, Message::SignalType::CALL_MESSAGE, 
                strlen(textMessage + 2) + 1, (const uint8_t*)textMessage + 2, 0, _clock.time());
            msg.setSource(_busId, call.localCallId);
            msg.setDest(_destLineFor(call), Message::UNKNOWN_CALL_ID);
            _bus.consume(msg);
        }
        // The "L" message contains the list of linked nodes.
        // L <MODE><NODE_NB>,<MODE><NODE_NB>,...
        // 
        //  MODE Each node number is prefixed by a connection MODE as follow:
        //    T Transceive mode, send and receive audio
        //    R Receive audio only
        //    C Connection is pending
        //  NODE_NB Linked node
        //
        //  If no other nodes are connected, the list is empty and only L is sent.
        else if (textMessage[0] == 'L') {
            // The initial "L " gets stripped here (a bare "L" is an empty list)
            const unsigned tl = strlen(textMessage);
            const char* list = tl >= 2 ? textMessage + 2 : "";
            call.linkList = list;
            MessageWrapper msg(Message::Type::SIGNAL, Message::SignalType::LINK_REPORT, 
                strlen(list), (const uint8_t*)list, 
                0, _clock.time());
            msg.setSource(_busId, call.localCallId);
            msg.setDest(_destLineFor(call), Message::UNKNOWN_CALL_ID);
            _bus.consume(msg);
        }
        // #### TODO: NEED TO STUDY THIS CASE MORE. CERTAINLY RELATED
        // #### TO TALKER ID FEATURE.
        else if (textMessage[0] == 'K') {
            _log.info("Keyup message received: [%s]", textMessage);
        }
        else {
            _log.infoDump("Unrecognized text", frame.buf(), frame.size());
        }
    }
    // HANGUP
    else if (frame.isTypeClass(FrameType::IAX2_TYPE_IAX, IAXSubclass::IAX2_SUBCLASS_IAX_HANGUP)) {
        _log.info("Call %u got HANGUP%s", call.localCallId, causeOf(frame).c_str()); 
        call.setState(Call::State::STATE_TERMINATE_REQUESTED);
    }
    // COMFORT NOISE
    else if (frame.getType() == 10) {
        // Completely ignore this
    }
    // DTMF press
    else if (frame.getType() == 12) {
        _log.info("Call %u DTMF Press %c", call.localCallId, (char)frame.getSubclass());

        PayloadDtmfPress payload;
        payload.symbol = (char)frame.getSubclass();

        MessageWrapper msg(Message::Type::SIGNAL, Message::SignalType::DTMF_PRESS, 
            sizeof(payload), (const uint8_t*)&payload, 0, _clock.time());
        msg.setSource(_busId, call.localCallId);
        msg.setDest(_destLineFor(call), Message::UNKNOWN_CALL_ID);
        _bus.consume(msg);
    }
    // DTMF release
    else if (frame.getType() == 1) {
        _log.info("Call %u DTMF Release %c", call.localCallId, (char)frame.getSubclass());
    }
    else {
        _log.info("Call %u UNRECOGNIZED FRAME %d/%d", call.localCallId,
            frame.getType(), frame.getSubclass());
        _log.infoDump("Frame", frame.buf(), frame.size());
    }
}

int LineIAX2::_allocateCallIx() {
    for (unsigned i = 0; i < _maxCalls; i++)
        if (!_calls[i].active)
            return i;
    return -1;
}

void LineIAX2::_processMiniFrame(const uint8_t* buf, unsigned bufLen,
    const sockaddr& unverifiedPeerAddr, uint32_t rxStampMs) {

    // Validate
    if (bufLen < 4) {
        return;
    }

    // Figure out which call this frame belong to (if any)
    uint16_t sourceCallId = unpack_uint16_be(buf) & 0x7fff;

    _visitActiveCallsIf(
        // Visitor
        [line=this, &log=_log, buf, bufLen, rxStampMs](Call& call) {

            call.lastFrameRxMs = line->_clock.time();
            call.lastRxVoiceFrameMs = line->_clock.timeUs() / 1000;

            // Get the short time from the frame and convert it into a 
            // full time. IMPORTANT: There is an assumption here that 
            // the remote time and local time are fairly close to each 
            // other in order for this conversion to work.
            uint16_t lowRemoteTime = unpack_uint16_be(buf + 2);
            uint32_t remoteTime = amp::SequencingBufferStd<MessageCarrier>::extendTime(lowRemoteTime,
                call.localElapsedMs(line->_clock));

            // Make a voice message from the network frame content and pass it
            // to the consumers. The audio starts after the 4-byte mini frame 
            // header. The actual length is used since some CODECs (ex: Opus) 
            // are variable-size.
            //
            // NOTE: The length must match exactly for a fixed-size CODEC. 
            // (Short frames used to be accepted and padded with whatever was
            // left in the receive buffer.)
            const unsigned payloadLen = bufLen - 4;
            if (maxVoiceFrameSize(call.codec) > 0) {
                if (isValidVoiceFrameSize(call.codec, payloadLen)) {
                    MessageWrapper voiceMsg(Message::Type::AUDIO, call.codec,
                        payloadLen, buf + 4, remoteTime, rxStampMs);
                    voiceMsg.setSource(line->_busId, call.localCallId);
                    voiceMsg.setDest(line->_destLineFor(call), Message::UNKNOWN_CALL_ID);
                    line->_bus.consume(voiceMsg);
                } else {
                    log.error("Voice frame size error %u", payloadLen);
                    return;
                }
            } else {
                log.error("Unsupported CODEC");
                return;
            }
        },
        // Predicate
        [sourceCallId, &unverifiedPeerAddr](const Call& call) {
            return call.remoteCallId == sourceCallId && call.isPeerAddrAndPort(unverifiedPeerAddr);
        }
    );
}

void LineIAX2::_processReceivedDNSPacket(const uint8_t* buf, unsigned bufLen,
    const sockaddr& peerAddr) {
    if (bufLen < 12)
        return;
    // Look at the request ID to see if it matches any active calls that
    // are waiting for DNS data to progress.
    uint16_t dnsRequestId = unpack_uint16_be(buf);
    _visitActiveCallsIf(
        // Visitor
        [buf, bufLen, &log=_log, line=this](Call& call) { 
            if (call.state == Call::State::STATE_LOOKUP_WAIT_0)
                line->_processDNSResponseSRV(call, buf, bufLen);
            else if (call.state == Call::State::STATE_LOOKUP_WAIT_1 ||
                call.state == Call::State::STATE_AUTH_WAIT_0d)
                line->_processDNSResponseA(call, buf, bufLen);
            else if (call.state == Call::State::STATE_AUTH_WAIT_0b)
                line->_processDNSResponsePublicKey(call, buf, bufLen);
            // Otherwise ignore
            else 
                log.info("Ignoring unexpected DNS response");
        },
        // Predicate
        [dnsRequestId](const Call& call) {
            // Does this call care about this DNS request?
            return call.dnsRequestId == dnsRequestId;
        }
    );
}

// This function gets called on a DNS response during node_number->SRV record lookup 
// for the call origination case. We are in STATE_LOOKUP_WAIT_0 state. 
//
// On failure the call is terminated. On success we move to the DNS A record lookup.

void LineIAX2::_processDNSResponseSRV(Call& call, 
    const uint8_t* buf, unsigned bufLen) {

    if (_trace)
        _log.infoDump("DNS response (SRV)", buf, bufLen);

    // Pull the port number and domain name from the response 
    uint16_t pri, weight, port;
    char srvHost[65];
    int rc1 = microdns::parseDNSAnswer_SRV(buf, bufLen,
        &pri, &weight, &port, srvHost, 65);
    if (rc1 < 0) {
        if (rc1 == -3) {
            _publishCallFailed(call.localNumber.c_str(), call.remoteNumber.c_str(),
                "Node is not registered");
        } else {
            _publishCallFailed(call.localNumber.c_str(), call.remoteNumber.c_str(),
                "DNS error (SRV)");
        }
        _terminateCall(call);
        return;
    }
    // #### TODO: This will be based on address type, but since
    // this is an IPv4 DNS lookup we assume that.
    call.peerAddr.ss_family = AF_INET;
    setIPPort(call.peerAddr, port);

    // Start a second DNS request
    call.dnsRequestId = _dnsRequestIdCounter++;
    if (_sendDNSRequestA(call.dnsRequestId, srvHost) != 0) 
        call.setState(Call::State::STATE_LOOKUP_FAILED);
    else
        call.setState(Call::State::STATE_LOOKUP_WAIT_1, DNS_REQUEST_TIMEOUT_MS, 
            Call::State::STATE_LOOKUP_FAILED);
}

// This function is called for the DNS response to an A lookup during the nodenumber->address
// resolution process used for call initiation. 
//
// OR:
//
// This function is called for the DNS response to an A lookup during the nodenumber->address
// resolution process used by a called node to validate a caller.

void LineIAX2::_processDNSResponseA(Call& call, 
    const uint8_t* buf, unsigned bufLen) {

    if (_trace)
        _log.infoDump("DNS response (A)", buf, bufLen);

    // Pull the IP address out of the DNS response
    uint32_t addr;
    int rc1 = microdns::parseDNSAnswer_A(buf, bufLen, &addr);
    if (rc1 < 0) {
        if (call.state == Call::State::STATE_LOOKUP_WAIT_1) {
            call.setState(Call::State::STATE_LOOKUP_FAILED);
        }
        else if (call.state == Call::State::STATE_AUTH_WAIT_0d) {
            if (call.authRequired) {
                _log.info("Call %u IP validation failed", call.localCallId);
                _terminateCall(call);
            }
            else {
                _log.info("IP address not authenticated, but not required");
                call.setState(Call::State::STATE_CALLER_VALIDATED);
            }
        }
        return;
    }

    char addrStr[64];
    formatIP4Address(addr, addrStr, 64);
    _log.info("DNS responded with %s", addrStr);
    call.dnsRequestId = 0;

    if (call.state == Call::State::STATE_LOOKUP_WAIT_1) {
        // Lock in the peer address
        setIPAddr(call.peerAddr, addrStr);
        // Now in a state to start actually connecting
        call.setState(Call::State::STATE_INITIATION_REQUESTED);
    }
    else if (call.state == Call::State::STATE_AUTH_WAIT_0d) {

        // Get the address of the peer and compare it to what DNS is claiming
        // to see if there is a match.

        char addrStrPeer[64];
        formatIPAddr((const sockaddr&)call.peerAddr, addrStrPeer, 64);

        if (strcmp(addrStr, addrStrPeer) == 0) {
            _log.info("Call %u IP validation succeeded", call.localCallId);
            call.setState(Call::State::STATE_CALLER_VALIDATED);
            call.isRegistered = true;
        } 
        else {
            if (call.authRequired) {
                _log.info("Call %u IP validation failed", call.localCallId);
                _terminateCall(call);
            }
            else {
                _log.info("IP address not authenticated, but not required");
                call.setState(Call::State::STATE_CALLER_VALIDATED);
            }
        }
    }
}

void LineIAX2::_processDNSResponsePublicKey(Call& call, 
    const uint8_t* buf, unsigned bufLen) {

    if (_trace)
        _log.infoDump("DNS response (TXT)", buf, bufLen);

    // Pull the port number and domain name from the response 
    char txt[256];
    int rc1 = microdns::parseDNSAnswer_TXT(buf, bufLen, txt, sizeof(txt));
    
    if (rc1 < 0) {
        _log.info("No public key registered, falling back to IP address authentication");
        // If the TXT lookup fails then go to regular IP address validation
        call.setState(Call::State::STATE_AUTH_REQUESTED_0c);
        return;
    }
    if (strlen(txt) != 64) {
        _log.info("Invalid public key registered, falling back to IP address authentication");
        // If the TXT lookup fails then go to regular IP address validation
        call.setState(Call::State::STATE_AUTH_REQUESTED_0c);
        return;
    }
    _log.info("Got Public: %s", txt);

    // Once a valid public key is obtained we launch an AUTHREQ challenge
    // to the calling peer.

    // #### TODO: ADD SYNTAX CHECKING ON HEX CHARACTERS
    // Convert the hex public key to binary 
    asciiHexToBin(txt, 64, call.publicKeyBin, 32);

    // Make a challenge nonce that uses some things that are unique to the call
    char challenge[32];
    snprintf(challenge, sizeof(challenge), "%u%u", call.localCallId, call.localStartMs);
    // NOTE: We are requiring AUTHMETHOD 0x08, which is ED25519. This authentication
    // method is not yet supported in the official IANA documentation but a formal
    // request has been raised to get it added.
    call.authMethod = 0x08;
    call.authChallenge = challenge;

    IAX2FrameFull authreqFrame;
    authreqFrame.setHeader(call.localCallId, call.remoteCallId, 
        call.dispenseElapsedMs(_clock), 
        call.outSeqNo, call.expectedInSeqNo, 
        FrameType::IAX2_TYPE_IAX, IAXSubclass::IAX2_SUBCLASS_IAX_AUTHREQ);
    authreqFrame.addIE_uint16(IEType::IAX2_IE_AUTHMETHODS, call.authMethod);
    authreqFrame.addIE_str(IEType::IAX2_IE_CHALLENGE, call.authChallenge);

    _sendFrameToPeer(authreqFrame, call);

    // If there is no response to the Ed25519 AUTHREQ request then we fall back
    // to the usual source IP address validation scheme.
    call.setState(Call::State::STATE_AUTHREP_WAIT_1, 
        CALL_INITIATION_TIMEOUS_MS, Call::State::STATE_AUTH_REQUESTED_0c);                
}

void LineIAX2::_progressCalls() {
    _visitActiveCallsIf(
        // Visitor
        [line=this](Call& call) {
            line->_progressCall(call);
        },
        // Predicate
        [](const Call& call) { return true; }
    );
}

// #### TODO: MOVE TO CALL CLASS

void LineIAX2::_progressCall(Call& call) {

    // Check for timeout
    if (call.stateTimeoutMs != 0)
        if (_clock.isPastWindow(call.stateStartMs, call.stateTimeoutMs))
            call.state = call.timeoutState;
        
    // Deal with side-specific states
    if (call.side == Call::Side::SIDE_CALLER)
        _progressCaller(call);
    else if (call.side == Call::Side::SIDE_CALLED)
        _progressCallee(call);

    // Deal with states that apply to both sides
    if (call.state == Call::State::STATE_HANGUP_REQUESTED) {
        _hangupCall(call);
    }
    else if (call.state == Call::State::STATE_TERMINATE_REQUESTED) {
        // Broadcast a message on the bus to inform listeners that 
        // the call was terminated.
        PayloadCallEnd payload;
        strcpyLimited(payload.localNumber, call.localNumber.c_str(), 
            sizeof(payload.localNumber));
        strcpyLimited(payload.remoteNumber, call.remoteNumber.c_str(), 
            sizeof(payload.remoteNumber));
        MessageWrapper msg(Message::Type::SIGNAL, Message::SignalType::CALL_END, 
            sizeof(payload), (const uint8_t*)&payload, 0, _clock.time());            
        msg.setSource(_busId, call.localCallId);
        msg.setDest(_destLineFor(call), Message::UNKNOWN_CALL_ID);
        _bus.consume(msg);
        _linkTold(call, false);

        call.setState(Call::State::STATE_TERMINATE_WAIT, 1000, Call::State::STATE_TERMINATED);
    }
    else if (call.state == Call::State::STATE_TERMINATE_WAIT) {
        // Calls are allowed to hangout in terminated state until the retransmit buffer is clear, 
        // or until a timeout has expired.
        if (call.reTx.isEmpty())
            call.setState(Call::State::STATE_TERMINATED);
    }
    else if (call.state == Call::State::STATE_TERMINATED) {
        _log.info("Call %u/%d has ended", call.localCallId, call.remoteCallId);
        call.reset();
    }
}

// This function does the call-level state machine that is specific to 
// a caller (i.e. originating an outbound call).

void LineIAX2::_progressCaller(Call& call) {

    if (call.state == Call::State::STATE_LOOKUP_REQUESTED) {
        // Generate a new DNS ID
        call.dnsRequestId = _dnsRequestIdCounter++;
        // Create the SRV query
        char srvHostName[256];
        snprintf(srvHostName, sizeof(srvHostName), 
            "_iax._udp.%s.nodes.%s", call.remoteNumber.c_str(), _aslDnsRoot);
        // Start the DNS lookup process
        if (_sendDNSRequestSRV(call.dnsRequestId, srvHostName) != 0) 
            call.setState(Call::State::STATE_LOOKUP_FAILED);
        else 
            call.setState(Call::State::STATE_LOOKUP_WAIT_0,
                DNS_REQUEST_TIMEOUT_MS, Call::State::STATE_LOOKUP_FAILED);
    }
    else if (call.state == Call::State::STATE_LOOKUP_FAILED) {
        // A private node's host may be one that only this computer knows (ex: in 
        // /etc/hosts), or an alias: the private node table has its address then
        std::string ip;
        if (!call.lookupHost.empty() && _privateNodes && 
            _privateNodes->address(call.remoteNumber.c_str(), ip)) {
            _log.info("No DNS answer for %s, using the address this computer has for it: %s",
                call.lookupHost.c_str(), ip.c_str());
            call.dnsRequestId = 0;
            setIPAddr(call.peerAddr, ip.c_str());
            call.setState(Call::State::STATE_INITIATION_REQUESTED);
            return;
        }
        if (!call.lookupHost.empty())
            _log.info("Can't find the address of %s", call.lookupHost.c_str());
        _publishCallFailed(call.localNumber.c_str(), call.remoteNumber.c_str(),
            "DNS lookup error");
        _terminateCall(call);
    }
    else if (call.state == Call::State::STATE_INITIATION_REQUESTED && call.appLogin && 
        call.appLoginName.empty()) {
        // App login: a token for this call first (ASL002: one for each call; a NEW
        // sent again for a CALLTOKEN challenge keeps the one it has)
        call.appTokenRequestId = _appTokenRequestIdCounter++;
        if (!_appTokenSource || !_appTokenSource->requestToken(call.appTokenRequestId)) {
            call.appTokenRequestId = 0;
            call.setState(Call::State::STATE_APPTOKEN_FAILED);
            return;
        }
        _log.info("Call to %s: asking AllStarLink for an app token for %s", 
            call.remoteNumber.c_str(), _appLoginCall.c_str());
        call.setState(Call::State::STATE_APPTOKEN_WAIT, APPTOKEN_TIMEOUT_MS,
            Call::State::STATE_APPTOKEN_FAILED);
    }
    else if (call.state == Call::State::STATE_APPTOKEN_WAIT) {
        std::string tokenOrWhy;
        const AppTokenSource::Status st = _appTokenSource ? 
            _appTokenSource->getToken(call.appTokenRequestId, tokenOrWhy) :
            AppTokenSource::Status::FAILED;
        if (st == AppTokenSource::Status::OK) {
            call.appTokenRequestId = 0;
            call.appLoginName = tokenOrWhy + "/" + _appLoginCall;
            _log.info("Call to %s: calling as an app (%s)", call.remoteNumber.c_str(), 
                _appLoginCall.c_str());
            call.setState(Call::State::STATE_INITIATION_REQUESTED);
        }
        else if (st == AppTokenSource::Status::FAILED) {
            call.appTokenRequestId = 0;
            _log.error("Call to %s: no app token: %s", call.remoteNumber.c_str(), 
                tokenOrWhy.c_str());
            _publishCallFailed(call.localNumber.c_str(), call.remoteNumber.c_str(),
                ("AllStarLink login failed: " + tokenOrWhy).c_str());
            _terminateCall(call);
        }
    }
    else if (call.state == Call::State::STATE_APPTOKEN_FAILED) {
        if (call.appTokenRequestId != 0 && _appTokenSource) {
            _appTokenSource->cancel(call.appTokenRequestId);
            call.appTokenRequestId = 0;
            _log.error("Call to %s: no app token: AllStarLink didn't answer", 
                call.remoteNumber.c_str());
            _publishCallFailed(call.localNumber.c_str(), call.remoteNumber.c_str(),
                "AllStarLink login failed: no answer");
        }
        else {
            _log.error("Call to %s: no app token (no AllStarLink login)", call.remoteNumber.c_str());
            _publishCallFailed(call.localNumber.c_str(), call.remoteNumber.c_str(),
                "AllStarLink login failed");
        }
        _terminateCall(call);
    }
    else if (call.state == Call::State::STATE_INITIATION_REQUESTED) { 
        
        char addr[64];
        formatIPAddrAndPort((const sockaddr&)call.peerAddr, addr, 64);
        _log.info("Initiating a call %s -> %s (%s)", 
            call.localNumber.c_str(), call.remoteNumber.c_str(), addr); 
        
        // Put sequence back to the beginning and generate a new call ID
        // #### TODO: THIS IS PROBLEMATIC BECAUSE SOME THINGS IN THE 
        // #### STATE NEED TO BE ESTABLISHED IN THE call() FUNCTION
        // #### AND SOME THINGS HERE.  KEEP THE RECONNECT CASE IN MIND
        // #### (WHICH DOESN'T GO THROUGH call() AGAIN).
        call.outSeqNo = 0;
        call.expectedInSeqNo = 0;
        call.localCallId = _localCallIdCounter++;
        call.remoteCallId = 0;
        call.reTx.clear();

        // Make a NEW frame
        //
        // A NEW message MUST include the 'version' IE, and it MUST be the first
        // IE; the order of other IEs is unspecified.  A NEW SHOULD generally
        // include IEs to indicate routing on the remote peer, e.g., via the
        // 'called number' IE or to indicate a peer partition or ruleset, the
        // 'called context' IE.  Caller identification and CODEC negotiation IEs
        // MAY also be included.
        IAX2FrameFull frame;
        frame.setHeader(call.localCallId, call.remoteCallId, 
            call.dispenseElapsedMs(_clock), 
            call.outSeqNo, call.expectedInSeqNo, 
            FrameType::IAX2_TYPE_IAX, IAXSubclass::IAX2_SUBCLASS_IAX_NEW);
        // From RFC: A NEW message MUST include the 'version' IE, and it MUST 
        // be the first IE; the order of other IEs is unspecified. 
        frame.addIE_uint16(IEType::IAX2_IE_VERSION, 0x0002);
        const fixedstring& calledNumber = call.dialNumber.empty() ? call.remoteNumber : 
            call.dialNumber;
        if (call.trunkChannel)
            frame.addIE_str(1, (std::string(calledNumber.c_str()) + "+ch" + 
                std::to_string(call.trunkChannel)).c_str());
        // ASL3's [allstar-public] dialplan has only the extension "s", and takes the
        // node from the CALLING_NUMBER below. It refuses a call that asks for the node
        // here ("No such context/extension").
        else if (call.appLogin)
            frame.addIE_str(1, "s", 1);
        else
            frame.addIE_str(1, calledNumber);
        // CODECs are mapped to letters using Asterisk's codec preference 
        // table (see codecLetterToMask()). Ex: "POHDN" means SLIN16, G722, 
        // SLIN8, ULAW, G726_AAL2.
        char codecPrefs[16];
        makeCodecPrefString(codecPrefs, sizeof(codecPrefs));
        frame.addIE_str(IEType::IAX2_IE_CODEC_PREFS, codecPrefs, strlen(codecPrefs));
        // An app gives the node it calls as its number (NODENUM=${CALLERID(num)} in
        // ASL3's [allstar-public] dialplan)
        frame.addIE_str(IEType::IAX2_IE_CALLING_NUMBER, call.appLogin ? calledNumber : call.localNumber);
        // Not sure what these are for?
        frame.addIE_uint8(38, 0x00);
        frame.addIE_uint8(39, 0x00);
        frame.addIE_uint16(40, 0x0000);
        // Unknown what this is, seen in WireShark when connecting to 55553
        // Per the IANA, this is unassigned.
        frame.addIE_uint32(57, 0x00000000);
        // Name of caller, not sent by Asterisk but used by Ampersand for advanced 
        // authentication
        if (call.appLogin)
            frame.addIE_str(IEType::IAX2_IE_CALLING_NAME, call.appLoginName.c_str());
        else if (!call.callingName.empty())
            frame.addIE_str(IEType::IAX2_IE_CALLING_NAME, call.callingName);
        frame.addIE_str(IEType::IAX2_IE_LANGUAGE, "en", 2);
        frame.addIE_str(IEType::IAX2_IE_USERNAME, call.callUser);

        // Desired CODEC
        // The 32-bit IEs carry the lower half of the bitfield (same as Asterisk)
        frame.addIE_uint32(IEType::IAX2_IE_FORMAT, (uint32_t)(call.desiredCodec & 0xffffffffULL));
        char desiredCodecWide[9];
        fillCodecWide(call.desiredCodec, desiredCodecWide);
        frame.addIE_str(IEType::IAX2_IE_FORMAT_WIDE, desiredCodecWide, 9);        

        // CODEC capabilities
        frame.addIE_uint32(IEType::IAX2_IE_CAPABILITY, (uint32_t)(getSupportedCodecs() & 0xffffffffULL));
        char capabilityCodecWide[9];
        fillCodecWide(getSupportedCodecs(), capabilityCodecWide);
        frame.addIE_str(IEType::IAX2_IE_CAPABILITY_WIDE, capabilityCodecWide, 9);

        // CPE ADSI - "Analog display services interface (ADSI)"
        // TODO: WHAT IS THIS FOR?
        frame.addIE_uint16(12, 0x0002);
        frame.addIE_uint32(31, makeIAX2Time());
        // Setup the call token.  NOTE: This will be blank 
        // the first time through.
        frame.addIE_str(54, call.calltoken);        

        _sendFrameToPeer(frame, call);

        // Clear the re-transmit queue to avoid having the NEW message 
        // sent again.
        call.reTx.clear();

        // The timeout is a bit longer here
        call.setState(Call::State::STATE_WAITING, 
            CALL_INITIATION_TIMEOUS_MS * 2, Call::State::STATE_WAITING_TIMEOUT);
    }
    else if (call.state == Call::State::STATE_WAITING_TIMEOUT) { 
        // #### TODO: Investigate whether the REJECT/HANGUP cases are 
        // #### handled explicitly since the error message would be 
        // #### different in that case.
        _publishCallFailed(call.localNumber.c_str(),call.remoteNumber.c_str(), 
            "Node not responding");
        _terminateCall(call);
    }
}

// This function does the call-level state machine that is specific to 
// a callee (i.e. receiving an inbound call).

void LineIAX2::_progressCallee(Call& call) {

    if (call.state == Call::State::STATE_AUTH_REQUESTED_0a) {
        // Make an public key lookup request. 
        call.dnsRequestId = _dnsRequestIdCounter++;

        char dnsName[256];
        snprintf(dnsName, sizeof(dnsName), 
            "aslpk.%s.%s", call.callingName.c_str(), _amprDnsRoot);
        _log.info("TXT lookup %s", dnsName);

        // Start the DNS lookup process. If this process fails (or times out) then we revert
        // to the source-IP-addressed based validation.
        if (_sendDNSRequestTXT(call.dnsRequestId, dnsName) != 0)
            call.setState(Call::State::STATE_AUTH_REQUESTED_0c);
        else
            call.setState(Call::State::STATE_AUTH_WAIT_0b, DNS_REQUEST_TIMEOUT_MS,
                Call::State::STATE_AUTH_REQUESTED_0c);
    }
    else if (call.state == Call::State::STATE_AUTH_REQUESTED_0c) {
        // Make an IP address lookup request. 
        call.dnsRequestId = _dnsRequestIdCounter++;
        char hostName[128];
        snprintf(hostName, sizeof(hostName), 
            "%s.nodes.%s", call.remoteNumber.c_str(), _aslDnsRoot);

        // Start the DNS lookup process. There is an important subtlety going on here:
        // if the DNS lookup process fails (or times out) the result depends on whether
        // authentication was even required. If not required we just proceed without
        // the DNS validation.

        if (_sendDNSRequestA(call.dnsRequestId, hostName) == 0) {
            if (call.authRequired)
                call.setState(Call::State::STATE_AUTH_WAIT_0d, DNS_REQUEST_TIMEOUT_MS,
                    Call::State::STATE_TERMINATED);
            else 
                // In the timeout case act as if everything was fine
                call.setState(Call::State::STATE_AUTH_WAIT_0d, DNS_REQUEST_TIMEOUT_MS,
                    Call::State::STATE_CALLER_VALIDATED);
        } 
        else {
            if (call.authRequired) {
                _log.error("Unable to start address validation, ignoring call");
                call.active = false;
            }
            else {
                _log.error("Unable to start address validation, not required");
                // Act as if everything was fine
                call.setState(Call::State::STATE_CALLER_VALIDATED);
            }
        } 
    }
    else if (call.state == Call::State::STATE_APPAUTH_REQUESTED) {
        call.appAuthRequestId = _appAuthRequestIdCounter++;
        if (_appAuthValidator && _appAuthValidator->requestValidation(call.appAuthRequestId, 
            call.appAuthToken, call.appAuthCallsign)) {
            call.setState(Call::State::STATE_APPAUTH_WAIT, APPAUTH_TIMEOUT_MS,
                Call::State::STATE_APPAUTH_FAILED);
        } else {
            _log.error("Call %u unable to start app token validation", call.localCallId);
            call.setState(Call::State::STATE_APPAUTH_FAILED);
        }
    }
    else if (call.state == Call::State::STATE_APPAUTH_WAIT) {
        fixedstring validatedCallsign;
        AppAuthValidator::Status st = _appAuthValidator->getResult(call.appAuthRequestId, 
            validatedCallsign);
        if (st == AppAuthValidator::Status::VALID) {
            call.appAuthRequestId = 0;
            _log.info("Call %u app token valid for %s", call.localCallId, 
                validatedCallsign.c_str());
            // Like ASL3, the callsign becomes the identity of the caller
            call.remoteNumber = validatedCallsign;
            call.callingName = validatedCallsign;
            call.isRegistered = true;
            call.setState(Call::State::STATE_CALLER_VALIDATED);
        }
        else if (st == AppAuthValidator::Status::INVALID) {
            call.appAuthRequestId = 0;
            call.setState(Call::State::STATE_APPAUTH_FAILED);
        }
    }
    else if (call.state == Call::State::STATE_APPAUTH_FAILED) {
        if (call.appAuthRequestId != 0 && _appAuthValidator) {
            _appAuthValidator->cancel(call.appAuthRequestId);
            call.appAuthRequestId = 0;
        }
        // A token that isn't validated (invalid, timed out, or the API 
        // couldn't be reached) is always rejected, as in the ASL3 dialplan,
        // whatever the node authentication mode is.
        _log.info("Call %u app token validation failed", call.localCallId);
        _rejectCall(call, "Authentication failed");
    }
    else if (call.state == Call::State::STATE_CALLER_VALIDATED) {

        // The node's allow/deny lists: the caller is who it says by now (a node
        // number, or an app's validated call sign). Trunks between hubs are
        // checked with their own secret instead.
        if (_admission && call.side == Call::Side::SIDE_CALLED && !call.trunk) {
            std::string why;
            if (!_admission(call.localNumber.c_str(), call.appClient || call.localUser, 
                call.remoteNumber.c_str(), why)) {
                _log.info("Call %u to %s refused: %s", call.localCallId, call.localNumber.c_str(), 
                    why.c_str());
                _rejectCall(call, "Not allowed");
                return;
            }
        }

        // A local user that calls again (ex: its network changed) replaces its
        // call that is still up (that would otherwise stay until it timed out)
        if (call.localUser) {
            const unsigned id = call.localCallId;
            const std::string who = call.remoteNumber.c_str(), node = call.localNumber.c_str();
            _dropIf([id, &who, &node](const Call& c) {
                return c.localCallId != id && c.localUser && 
                    (c.state == Call::State::STATE_LINKED || c.state == Call::State::STATE_UP) &&
                    who == c.remoteNumber.c_str() && node == c.localNumber.c_str();
            });
        }

        // The same for a node that calls again without having hung up (ex: a SharkRF
        // M1KE that gave up on its call). Only from the same address, so that 
        // nobody else can end a node's call by using its number. Not for apps: one 
        // person can have two of them on the same network.
        else if (call.side == Call::Side::SIDE_CALLED && !call.appClient && !call.trunk) {
            const Call& now = call;
            const unsigned dropped = _dropIf([&now](const Call& c) {
                return c.localCallId != now.localCallId && c.side == Call::Side::SIDE_CALLED &&
                    !c.appClient && !c.localUser && !c.trunk &&
                    (c.state == Call::State::STATE_LINKED || c.state == Call::State::STATE_UP) &&
                    c.remoteNumber == now.remoteNumber.c_str() && 
                    c.localNumber == now.localNumber.c_str() &&
                    c.isPeerAddr((const sockaddr&)now.peerAddr);
            });
            if (dropped)
                _log.info("Node %s called %s again, its earlier call was still up", 
                    call.remoteNumber.c_str(), call.localNumber.c_str());
        }

        // Send the ACCEPT message
        IAX2FrameFull acceptFrame;
        acceptFrame.setHeader(call.localCallId, call.remoteCallId, 
            call.dispenseElapsedMs(_clock), 
            call.outSeqNo, call.expectedInSeqNo, 
            FrameType::IAX2_TYPE_IAX, IAXSubclass::IAX2_SUBCLASS_IAX_ACCEPT);
        acceptFrame.addIE_uint32(IEType::IAX2_IE_FORMAT, (uint32_t)(call.codec & 0xffffffffULL));
        char codecWide[9];
        fillCodecWide(call.codec, codecWide);
        acceptFrame.addIE_str(IEType::IAX2_IE_FORMAT_WIDE, codecWide, 9);
        _sendFrameToPeer(acceptFrame, call);

        _log.info("Call %u accepted from %s %s using CODEC %016llX",
            call.localCallId,
            call.remoteNumber.c_str(), call.callUser.c_str(), 
            (unsigned long long)call.codec);

        call.trusted = true;
        call.setState(Call::State::STATE_LINKED);

        PayloadCallStart payload;
        payload.codec = call.codec;
        payload.startMs = call.localStartMs;
        payload.sourceAddrValidated = call.isRegistered;
        // (a local user is a station without a node number, as an app is)
        payload.appClient = call.appClient || call.localUser;
        payload.backdoor = call.backdoor;
        strcpyLimited(payload.localNumber, call.localNumber.c_str(), sizeof(payload.localNumber));
        strcpyLimited(payload.remoteNumber, call.remoteNumber.c_str(), sizeof(payload.remoteNumber));
        payload.originated = false;
        _peerInfo(call, payload);

        MessageWrapper msg(Message::Type::SIGNAL, Message::SignalType::CALL_START, 
            sizeof(payload), (const uint8_t*)&payload, 0, _clock.time());
        msg.setSource(_busId, call.localCallId);
        msg.setDest(_destLineFor(call), Message::UNKNOWN_CALL_ID);
        _bus.consume(msg);
        _linkTold(call, true);
    }

    // In the ACCEPTED state we let the caller know 
    // and then switch into LINKED mode until the 
    // application accepts the call.
    else if (call.state == Call::State::STATE_LINKED) {

        // Send the ANSWER message
        IAX2FrameFull answerFrame;
        answerFrame.setHeader(call.localCallId, call.remoteCallId, 
            call.dispenseElapsedMs(_clock), 
            call.outSeqNo, call.expectedInSeqNo, FrameType::IAX2_TYPE_CONTROL, 
            ControlSubclass::IAX2_SUBCLASS_CONTROL_ANSWER);
        _sendFrameToPeer(answerFrame, call);

        // Send the STOP_SOUNDS message
        IAX2FrameFull stopSoundsFrame;
        stopSoundsFrame.setHeader(call.localCallId, call.remoteCallId, 
            call.dispenseElapsedMs(_clock), 
            call.outSeqNo, call.expectedInSeqNo, FrameType::IAX2_TYPE_CONTROL, 
            ControlSubclass::IAX2_SUBCLASS_CONTROL_STOP_SOUNDS);
        _sendFrameToPeer(stopSoundsFrame, call);

        call.setState(Call::State::STATE_UP);
    }
}

// On 8-June-2026 Patrick N2DYI observed that HamVOIP nodes will automatically
// reconnect a call that does not use the !!DISCONNECT!! text message. This is 
// needed to avoid a reconnect loop.
//
// This function sends the !!DISCONNECT!! text and then enters a state waiting
// for a HANGUP to happen. If nothing happens after a few seconds then we will
// proactively initiate a HANGUP.

void LineIAX2::_disconnectCall(Call& call) {

    IAX2FrameFull textFrame;
    textFrame.setHeader(call.localCallId, call.remoteCallId, 
        call.dispenseElapsedMs(_clock), 
        call.outSeqNo, call.expectedInSeqNo, FrameType::IAX2_TYPE_TEXT, 0);
    // NOTE: INCLUDING NULL!
    textFrame.setBody((const uint8_t*)"!!DISCONNECT!!", 15);
    _sendFrameToPeer(textFrame, call);

    // Wait for a few seconds to see if we get a hangup from the side
    call.setState(Call::State::STATE_DISCONNECT_WAIT, DISCONNECT_TIMEOUT_MS, 
        Call::State::STATE_HANGUP_REQUESTED);
}

void LineIAX2::_hangupCall(Call& call) {

    IAX2FrameFull hangupFrame;
    hangupFrame.setHeader(call.localCallId, call.remoteCallId, 
        call.dispenseElapsedMs(_clock), 
        call.outSeqNo, call.expectedInSeqNo, IAX2_TYPE_IAX, IAX2_SUBCLASS_IAX_HANGUP);
    // Setup CAUSECODE of 16 ("normal clearing"). 
    const char causeCode[] = { 16 };
    hangupFrame.addIE_str(IEType::IAX2_IE_CAUSECODE, causeCode, 1);
    hangupFrame.addIE_str(IEType::IAX2_IE_CAUSE, "Call ended");
    _sendFrameToPeer(hangupFrame, call);
    
    // Go into a state that will publish a CALL_END message
    call.setState(Call::State::STATE_TERMINATE_REQUESTED);
}

void LineIAX2::_terminateCall(Call& call) {
    call.setState(Call::State::STATE_TERMINATE_WAIT, 1000, Call::State::STATE_TERMINATED);
}

void LineIAX2::_dtmfGen(char symbol) {
    // For now we send on all
    _visitActiveCallsIf(
        [this, symbol](Call& call) { 
            call.dtmfGen(this->_log, this->_clock, *this, symbol); 
        },
        [](const Call& call) { return true; }
    );
}

unsigned LineIAX2::getActiveCalls() const {
    unsigned result = 0;
    _visitActiveCallsIf(
        [&result](const Call& call) { result++; },
        [](const Call& call) { return true; }
    );
    return result;
}

/**
 * This function gets called when an audio/text message is available.
 */
void LineIAX2::consume(const Message& msg) {  

    // Look at for non-call signals
    if (msg.isSignal(Message::SignalType::DROP_ALL_CALLS)) {
        dropAllNonPermanent();
    } else if (msg.isSignal(Message::SignalType::DROP_ALL_CALLS_OUTBOUND)) {
        dropAllOutbound();
    } else if (msg.isSignal(Message::SignalType::DROP_CALL)) {
        dropCall(msg.getDestCallId());
    } 
    // This signal requests an outbound call 
    else if (msg.isSignal(Message::SignalType::CALL_NODE)) {
        PayloadCall* payload = (PayloadCall*)msg.body();
        assert(msg.size() == sizeof(PayloadCall));
        int rc = call(payload->localNumber, payload->targetNumber);
        if (rc != 0) {
            // If the call fails then build a message that contains
            // the details suitable for display to an end-user.
            if (rc == -4) {
                _publishCallFailed(payload->localNumber, payload->targetNumber,
                    "Node number syntax error");
            } else if (rc == -1) {
                _publishCallFailed(payload->localNumber, payload->targetNumber,
                    "Node already connected");
            } else if (rc == -2) {
                _publishCallFailed(payload->localNumber, payload->targetNumber,
                    "Call limit exceeded");
            } else if (rc == -5) {
                _publishCallFailed(payload->localNumber, payload->targetNumber,
                    "Address format error");
            } else if (rc == -10) {
                _publishCallFailed(payload->localNumber, payload->targetNumber,
                    "IAX port not open");
            } else {
                _publishCallFailed(payload->localNumber, payload->targetNumber,
                    "Other error");
            }
        }
    } else if (msg.isSignal(Message::SignalType::DTMF_GEN)) {
        
        // #### TODO: WE DON'T NEED A STRUCT FOR THIS!
        
        PayloadDtmfGen payload;
        assert(sizeof(payload) == msg.size());
        memcpy(&payload, msg.body(), msg.size());
        if (msg.getDestCallId() == Message::UNKNOWN_CALL_ID)
            _dtmfGen(payload.symbol);
        else
            _visitActiveCallsIf(
                [this, &payload](Call& call) { call.dtmfText(_log, *this, payload.symbol); },
                [&msg](const Call& call) { return call.localCallId == msg.getDestCallId(); });
    }
    // Everything else gets handed to the calls for processing.
    else {
        _visitActiveCallsIf(
            // Visitor
            [line=this, &msg](Call& call) {
                if (msg.getType() == Message::Type::AUDIO) {

                    // At the moment we are assuming that the CODEC isn't changing 
                    // after negotiation.
                    if ((CODECType)msg.getFormat() != call.codec) {
                        line->_log.error("Voice frame with unexpected CODEC");
                        return;
                    }

                    // Make sure the frame fits in a full or mini frame
                    if (msg.size() > MAX_VOICE_FRAME_SIZE) {
                        line->_log.error("Voice frame too large %u", msg.size());
                        return;
                    }

                    // Figure out which kind of frame to send.  This follows 
                    // some tricky logic defined in RFC 5456 Section 8.1.2.
                    // 
                    // "Mini frames carry a 16-bit time-stamp, which is the lower 16 bits
                    // of the transmitting peer's full 32-bit time-stamp for the call.
                    // The time-stamp allows synchronization of incoming frames so that
                    // they MAY be processed in chronological order instead of the
                    // (possibly different) order in which they are received.  The 16-bit
                    // time-stamp wraps after 65.536 seconds, at which point a full frame
                    // SHOULD be sent to notify the remote peer that its time-stamp has
                    // been reset.  A call MUST continue to send mini frames starting
                    // with time-stamp 0 even if acknowledgment of the resynchronization
                    // is not received."
                    //
                    // In order to implement this we keep track of the 32-bit timestamp 
                    // of each voice frame sent (full or mini) and watch for the overflow 
                    // between the lower 16 and upper 16 bits of the timestamp.

                    // One other important thing here related to timing. The voice 
                    // frames are sent out with the elapsed time aligned to 20ms boundaries.
                    // We keep track of the previous elapsed time used to make sure that 
                    // we don't sent out two voice frames with the same timestamp.
                    //
                    uint32_t elapsed = call.dispenseElapsedMsForVoice(msg);
                    //line->_log.info("Send e %u", elapsed);
                    // The wrap case is identified by looking at the top 16 bits of the 
                    // last voice frame we transmitted.
                    bool hasWrapped = call.lastVoiceFrameElapsedMs == 0 || 
                        (elapsed & 0xffff0000) != (call.lastVoiceFrameElapsedMs & 0xffff0000);
                    // In the wrap case we send a full frame
                    if (hasWrapped) {
                        IAX2FrameFull voiceFrame;
                        voiceFrame.setHeader(call.localCallId, call.remoteCallId, 
                            elapsed, 
                            call.outSeqNo, call.expectedInSeqNo, 
                            FrameType::IAX2_TYPE_VOICE, 
                            // CODECs >= 0x80 (ex: SLIN16, G722) must be
                            // compressed to fit into the subclass byte
                            compressCodecSubclass(call.codec));
                        voiceFrame.setBody(msg.body(), msg.size());
                        line->_sendFrameToPeer(voiceFrame, call);
                    }
                    // If no wrap then we can safely use a mini-frame
                    else {
                        // Large enough for the biggest code (checked above)
                        uint8_t miniFrame[MAX_VOICE_FRAME_SIZE + 4];
                        // We make sure the F bit =0 to indicate a mini-frame
                        pack_uint16_be((0x7fff & call.localCallId), miniFrame);
                        // Send only the lower 16 bits of the timestamp per the spec
                        pack_uint16_be(0xffff & elapsed, miniFrame + 2);
                        memcpy(miniFrame + 4, msg.body(), msg.size());
                        line->_sendFrameToPeer(miniFrame, msg.size() + 4, 
                            (const sockaddr&)call.peerAddr);
                    }

                    call.lastTxVoiceFrameMs = line->_clock.timeUs() / 1000;
                    call.lastVoiceFrameElapsedMs = elapsed;
                }
                else if (msg.getType() == Message::Type::SIGNAL) {
                    if (msg.getFormat() == Message::SignalType::CALL_TERMINATE) {
                        line->_disconnectCall(call);
                    } 
                    // This is the case where an UNKEY is requested by something 
                    // on the internal bus. Create an UNKEY frame and send it out.
                    else if (msg.getFormat() == Message::SignalType::RADIO_UNKEY_GEN) {                        
                        //line->_log.info("Call %u sending unkey", call.localCallId);
                        IAX2FrameFull frame;
                        frame.setHeader(call.localCallId, call.remoteCallId, 
                            call.dispenseElapsedMs(line->_clock), 
                            call.outSeqNo, call.expectedInSeqNo, 
                            FrameType::IAX2_TYPE_CONTROL,
                            ControlSubclass::IAX2_SUBCLASS_CONTROL_UNKEY);
                        line->_sendFrameToPeer(frame, call);
                    }
                    // Text for another hub (only ever on a trunk call)
                    else if (msg.getFormat() == Message::SignalType::CALL_TEXT && call.trunk &&
                        msg.size() > 1 && msg.size() <= MAX_TEXT_MESSAGE_SIZE) {
                        IAX2FrameFull frame;
                        frame.setHeader(call.localCallId, call.remoteCallId, 
                            call.dispenseElapsedMs(line->_clock), 
                            call.outSeqNo, call.expectedInSeqNo, 
                            FrameType::IAX2_TYPE_TEXT, 0);
                        // (the body includes the null)
                        frame.setBody(msg.body(), msg.size());
                        line->_sendFrameToPeer(frame, call);
                    }
                    /*
                    // This is the case when the TALKERID is being asserted
                    else if (msg.getFormat() == Message::SignalType::CALL_TALKERID) {                        
                        // A text telemetry frame is used for this control
                        IAX2FrameFull frame;
                        frame.setHeader(call.localCallId, call.remoteCallId, 
                            call.dispenseElapsedMs(line->_clock), 
                            call.outSeqNo, call.expectedInSeqNo, 
                            FrameType::IAX2_TYPE_TEXT, 0);
                        // Pull out the talker ID
                        char talkerId[33];
                        strcpyLimited(talkerId, (const char*)msg.body(), sizeof(talkerId));
                        // Build a full text message
                        char text[128];
                        snprintf(text, sizeof(text), "T %s TALKERID,%s", 
                            call.localNumber.c_str(), talkerId);
                        // NOTE: Including null!
                        frame.setBody((const uint8_t*)text, strlen(text) + 1);
                        line->_sendFrameToPeer(frame, call);
                    }
                    */
                }
            },
            // Predicate (filters the calls)
            [&msg](const Call& call) {
                return call.state == Call::State::STATE_UP &&
                    msg.getDestCallId() == call.localCallId;
            }
        );
    }
}

void LineIAX2::_sendACK(uint32_t timeStamp, Call& call) {    
    // RFC Section 6.9.1: "And MUST return the same time-stamp it 
    // received.  This time-stamp allows the originating peer to 
    // determine to which message the ACK is responding."
    //
    // RFC Section 6.9.1: "It MUST also not change the sequence number
    // counters."
    //
    IAX2FrameFull frame;
    frame.setHeader(call.localCallId, call.remoteCallId, timeStamp,
        call.outSeqNo, call.expectedInSeqNo, FrameType::IAX2_TYPE_IAX, 
        IAXSubclass::IAX2_SUBCLASS_IAX_ACK);
    // Go straight to the wire, bypassing the retransmit buffer
    _sendFrameToPeer(frame, (const sockaddr&)call.peerAddr);
}

void LineIAX2::_rejectCall(Call& call, const char* cause) {
    IAX2FrameFull frame;
    frame.setHeader(call.localCallId, call.remoteCallId, 
        call.dispenseElapsedMs(_clock), 
        call.outSeqNo, call.expectedInSeqNo, 
        FrameType::IAX2_TYPE_IAX, IAXSubclass::IAX2_SUBCLASS_IAX_REJECT);
    // See section 8.6.21
    frame.addIE_str(IEType::IAX2_IE_CAUSE, cause);
    _sendFrameToPeer(frame, call);
    _terminateCall(call);
}

void LineIAX2::_sendMD5AuthReq(Call& call) {
    // MD5 method
    call.authMethod = 0x02;
    // Make a challenge nonce that uses some things that are unique to the call
    // (and a random part: a local user's secret is only as safe as this is new)
    char challenge[40];
    static std::mt19937 rng(std::random_device{}());
    snprintf(challenge, sizeof(challenge), "%u%u%09u", call.localCallId, call.localStartMs,
        (unsigned)(rng() % 1000000000u));
    call.authChallenge = challenge;

    IAX2FrameFull authreqFrame;
    authreqFrame.setHeader(call.localCallId, call.remoteCallId, 
        call.dispenseElapsedMs(_clock), 
        call.outSeqNo, call.expectedInSeqNo, 
        FrameType::IAX2_TYPE_IAX, IAXSubclass::IAX2_SUBCLASS_IAX_AUTHREQ);
    authreqFrame.addIE_uint16(IEType::IAX2_IE_AUTHMETHODS, call.authMethod);
    authreqFrame.addIE_str(IEType::IAX2_IE_CHALLENGE, call.authChallenge);
    // Asterisk sends the USERNAME back in the AUTHREQ
    if (!call.callUser.empty())
        authreqFrame.addIE_str(IEType::IAX2_IE_USERNAME, call.callUser);

    _sendFrameToPeer(authreqFrame, call);

    call.setState(Call::State::STATE_AUTHREP_WAIT_1, CALL_INITIATION_TIMEOUS_MS,
        Call::State::STATE_TERMINATED);
    call.active = true;
}

bool LineIAX2::_getCodecIE(const IAX2FrameFull& frame, uint8_t wideId, 
    uint8_t narrowId, uint64_t* codecs, bool* legacyAmpersand) {
    uint64_t wideCodecs = 0;
    uint8_t wide[9];
    int wideLen = frame.getIE_raw(wideId, wide, sizeof(wide));
    bool haveWide = wideLen > 0 && parseCodecWide(wide, (unsigned)wideLen, &wideCodecs);
    uint32_t narrowCodecs = 0;
    bool haveNarrow = frame.getIE_uint32(narrowId, &narrowCodecs);
    return resolveCodecIEs(haveNarrow, narrowCodecs, haveWide, wideCodecs, 
        codecs, legacyAmpersand);
}

void LineIAX2::_sendREJECT(uint16_t destCall, const sockaddr& peerAddr, const char* cause) {
    IAX2FrameFull frame;
    frame.setHeader(0, destCall, 0, 0, 0, 6, 6);
    // See section 8.6.21
    frame.addIE_str(IEType::IAX2_IE_CAUSE, cause);
    _sendFrameToPeer(frame, peerAddr);
}

void LineIAX2::_sendFrameToPeer(const IAX2FrameFull& frame, Call& call) {    

    // Check to see if we even have an address for this peer. There are a few
    // situations where this can happen: (1) very early phase before the 
    // IP address of a call has come back (2) if a call that never gets 
    // an address goes through the hangup process.
    if (call.peerAddr.ss_family == 0) {
        _log.error("Call %d/%d unable to send %d/%d, no peer address",
            call.localCallId, call.remoteCallId, 
            (int)frame.getType(), (int)frame.getSubclass());
        return;
    }

    // Save the frame into the retransmission buffer, just in case. This buffer 
    // gets popped by incoming messages with higher expected sequence numbers.
    if (!call.reTx.push(_clock.time(), 0, (const uint8_t*)frame.buf(), frame.size())) {
        call.reTxFullCount++;
        const uint32_t nowMs = _clock.time();
        if (call.reTxFullCount == 1 || nowMs - call.reTxFullLogMs >= VNAK_LOG_MS) {
            _log.error("Call %u/%u retx buffer full %u (%u frame(s) not kept)", call.localCallId, 
                call.remoteCallId, call.reTx.getUsed(), call.reTxFullCount);
            call.reTxFullLogMs = nowMs;
            call.reTxFullCount = 0;
        }
    }

    // Do the actual transmission on the socket
    _sendFrameToPeer(frame, (const sockaddr&)call.peerAddr);

    // Adjust the outbound sequence number as needed
    if (frame.shouldIncrementSequence())
        call.outSeqNo++;
}

void LineIAX2::_sendFrameToPeer(const IAX2FrameFull& frame, 
    const sockaddr& peerAddr) {

    if (_trace) {
        char addrStr[64];
        formatIPAddrAndPort(peerAddr, addrStr, 64);
        _log.info("Sending frame to %s", addrStr);
        char msg[64];
        snprintf(msg, 64, "====> SC=%d DC=%d OS=%d IS=%d TY=%d SC=%d %s",
            frame.getSourceCallId(), frame.getDestCallId(), 
            frame.getOSeqNo(), frame.getISeqNo(),
            frame.getType(), frame.getSubclass(),
            iax2TypeDesc(frame.getType(), frame.getSubclass()));
        _log.infoDump(msg, frame.buf(), frame.size());
    }

    _sendFrameToPeer(frame.buf(), frame.size(), peerAddr);
}

//static int dropSendCount = 0;

// NOTE: This is the ONLY place where IAX socket transmissions happen.
void LineIAX2::_sendFrameToPeer(const uint8_t* b, unsigned len, 
    const sockaddr& peerAddr) {

    if (_iaxSockFd == -1)
        return;

    // Used for testing message recovery
    //if (++dropSendCount % 10 == 0) {
    //    _log.info("Dropped outbound packet");
    //    return;
    //}

    int rc = ::sendto(_iaxSockFd, 
// Windows uses slightly different types on the socket calls
#ifdef _WIN32    
        (const char*)b,
#else
        b,
#endif
        len, 0, &peerAddr, getIPAddrSize(peerAddr));

    if (rc < 0) {
// No errno on Windows
#ifdef _WIN32
        if (WSAGetLastError() == WSAENETUNREACH) {
#else
        if (errno == ENETUNREACH) {
#endif        
            char temp[64];
            formatIPAddrAndPort(peerAddr, temp, 64);
            _log.error("Network is unreachable to %s", temp);
        } else {
            char temp[64];
            formatIPAddrAndPort(peerAddr, temp, 64);
            _log.error("Send error %d %s %d", errno, temp, len);
        }
    }
    else {
        _captureTxPacket(b, len, peerAddr);
    }

#ifdef __linux__
    // Take a look at the kernel buffer. Relevant for large-scale
    // servers where the UDP buffers may overflow.
    int bytes_in_buffer = 0;
    if (ioctl(_iaxSockFd, SIOCOUTQ, &bytes_in_buffer) == -1) {
    } else {
        if ((unsigned)bytes_in_buffer > ((_txSocketBufferSize * 3) / 4)) {
            _txBufferFullCount++;
            const uint32_t nowMs = _clock.time();
            if (nowMs - _txBufferLogMs >= 1000) {
                _log.info("Socket transmit buffer >75 percent at %d (%u time(s))", bytes_in_buffer,
                    _txBufferFullCount);
                _txBufferLogMs = nowMs;
                _txBufferFullCount = 0;
            }
        }
    }
#endif
}

int LineIAX2::_sendDNSRequest(const uint8_t* dnsPacket, unsigned dnsPacketLen) {

    if (_trace)
        _log.infoDump("DNS request", dnsPacket, dnsPacketLen);

    // Send the query to a DNS server
    struct sockaddr_in dest_addr;
    memset(&dest_addr, 0, sizeof(dest_addr));
    dest_addr.sin_family = AF_INET;
    dest_addr.sin_port = htons(53);
    inet_pton(AF_INET, DNS_IP_ADDR, &dest_addr.sin_addr); 
    int rc = ::sendto(_dnsSockFd, 
// Windows uses slightly different types on the socket calls
#ifdef _WIN32    
        (const char*)dnsPacket, 
#else
        dnsPacket, 
#endif
        dnsPacketLen, 0, (struct sockaddr*)&dest_addr, sizeof(dest_addr));
    if (rc < 0) {
        _log.info("Failed to send DNS request %d %d", rc, errno);
        return rc;
    }
    return 0;
}

int LineIAX2::_sendDNSRequestSRV(uint16_t requestId, const char* name) {    

    _log.info("Making DNS request (SRV) for %s", name);

    // Make the query
    const unsigned dnsPacketCapacity = 128;
    uint8_t dnsPacket[dnsPacketCapacity];
    int rc0 = microdns::makeDNSQuery_SRV(requestId, name, dnsPacket, dnsPacketCapacity);
    if (rc0 < 0) {
        _log.error("Unable to make DNS SRV query");
        return rc0;
    }
    unsigned dnsPacketLen = rc0;
    return _sendDNSRequest(dnsPacket, dnsPacketLen);
}

int LineIAX2::_sendDNSRequestA(uint16_t requestId, const char* name) {    

    _log.info("Making DNS request (A) for %s", name);

    // Make the query
    const unsigned dnsPacketCapacity = 128;
    uint8_t dnsPacket[dnsPacketCapacity];
    int rc0 = microdns::makeDNSQuery_A(requestId, name, dnsPacket, dnsPacketCapacity);
    if (rc0 < 0) {
        _log.error("Unable to make DNS A query");
        return rc0;
    }
    unsigned dnsPacketLen = rc0;
    return _sendDNSRequest(dnsPacket, dnsPacketLen);
}

int LineIAX2::_sendDNSRequestTXT(uint16_t requestId, const char* name) {    

    _log.info("Making DNS request (TXT) for %s", name);

    // Make the query
    const unsigned dnsPacketCapacity = 128;
    uint8_t dnsPacket[dnsPacketCapacity];
    int rc0 = microdns::makeDNSQuery_TXT(requestId, name, dnsPacket, dnsPacketCapacity);
    if (rc0 < 0) {
        _log.error("Unable to make DNS TXT query");
        return rc0;
    }
    unsigned dnsPacketLen = rc0;
    return _sendDNSRequest(dnsPacket, dnsPacketLen);
}

void LineIAX2::oneSecTick() { 

    // The link lists are sent every 10 s, and when something in them has changed
    // (a node that decides by them whether it can connect has to know)
    if (_linkReports) {
        size_t h = 0;
        auto mix = [&h](const std::string& s) { h = h * 1000003 + std::hash<std::string>()(s); };
        _visitActiveCallsIf(
            [this, &mix](const Call& call) {
                if (_linkListAllowed)
                    mix(_linkListAllowed(call.localCallId) ? "+" : "-");
                mix(call.remoteNumber.c_str());
                mix(call.localNumber.c_str());
                mix(call.linkList);
            },
            [](const Call& call) { return call.state == Call::State::STATE_UP; }
        );
        if (h != _linkListsHash) {
            _linkListsHash = h;
            _visitActiveCallsIf(
                [line=this](Call& call) { call.sendLinkList(line->_clock, *line, true); },
                [](const Call& call) { return call.state == Call::State::STATE_UP; }
            );
        }
    }

    _visitActiveCallsIf(
        // This function will be called for each active call in the system.
        // (Even the terminated ones)
        [line=this](Call& call) {
            call.oneSecTick(line->_log, line->_clock, *line);
        },
        // Predicate
        [](const Call& call) { return true; }       
    );

    // Publish the status messages for each call. This is useful to keep 
    // UIs up to date
    _visitActiveCallsIf(
        // This function will be called for each active call in the system.
        // (Even the terminated ones)
        [this](Call& call) {
            PayloadCallStatus status;
            status.lastRxMs = call.lastRxVoiceFrameMs;
            status.lastTxMs = call.lastTxVoiceFrameMs;
            MessageWrapper msg(Message::Type::SIGNAL, Message::SignalType::CALL_STATUS, 
                sizeof(status), (const uint8_t*)&status, 0, 0);
            msg.setSource(_busId, call.localCallId);
            msg.setDest(_destLineFor(call), Message::UNKNOWN_CALL_ID);
            // #### TODO: NEED TO PUBLISH THIS SOMEWHERE!
        },
        // Predicate
        [](const Call& call) { return true; }
    );
}

void LineIAX2::tenSecTick() {

    _visitActiveCallsIf(
        [line = this](Call& call) {
            call.tenSecTick(line->_log, line->_clock, *line);
        },
        // Predicate
        [](const Call& call) { return true; }
    );

    // An optional feature to generate a POKE request out to an arbitrary server.
    // This would be used to keep a UDP firewall hole open.

    if (_pokeEnabled && _pokeAddr[0] != 0) {
        
        sockaddr_storage pokeAddr;
        parseIPAddrAndPort(_pokeAddr, pokeAddr);
        IAX2FrameFull poke2;
        poke2.setHeader(
            // Call IDs unused
            0, 0,
            // Keep passing through same time (for diagnostics)
            7777,
            // SEQ UNUSED
            0, 0, 
            FrameType::IAX2_TYPE_IAX, 
            IAXSubclass::IAX2_SUBCLASS_IAX_POKE);

        // NOTE: This isn't in the RFC, but we include the calling node in the 
        // poke message. This is useful as part of the firewall/CGNAT mitigation
        // strategy.
        if (_pokeNodeNumber[0] != 0)
            poke2.addIE_str(IEType::IAX2_IE_CALLING_NUMBER, _pokeNodeNumber);

        _sendFrameToPeer(poke2, (const sockaddr&)pokeAddr);
    }
}

void LineIAX2::_visitActiveCallsIf(std::function<void(LineIAX2::Call& call)> v,
    std::function<bool(const LineIAX2::Call& call)> predicate) {
    for (unsigned i = 0; i < _maxCalls; i++) {
        Call& call = _calls[i];
        if (call.active && predicate(call))
            v(call);
    }
}

void LineIAX2::_visitActiveCallsIf(std::function<void(const LineIAX2::Call& call)> v,
    std::function<bool(const LineIAX2::Call& call)> predicate) const {
    for (unsigned i = 0; i < _maxCalls; i++) {
        const Call& call = _calls[i];
        if (call.active && predicate(call))
            v(call);
    }
}

void LineIAX2::_publishCallFailed(const char* localNumber, const char* remoteNumber, 
    const char* text) {
    _log.info("Call %s->%s failed: %s", localNumber, remoteNumber, text);
    PayloadCallFailed payload;
    strcpyLimited(payload.targetNumber, remoteNumber, sizeof(payload.targetNumber));
    strcpyLimited(payload.message, text, sizeof(payload.message));
    MessageWrapper msg(Message::Type::SIGNAL, Message::SignalType::CALL_FAILED, 
        sizeof(payload), (const uint8_t*)&payload, 0, _clock.time());
    msg.setSource(_busId, Message::UNKNOWN_CALL_ID);
    msg.setDest(_destLineForNumber(localNumber), Message::UNKNOWN_CALL_ID);
    _bus.consume(msg);
}

bool LineIAX2::_isLoopback(const sockaddr& a) {
    if (a.sa_family == AF_INET)
        return (ntohl(((const sockaddr_in&)a).sin_addr.s_addr) >> 24) == 127;
    if (a.sa_family == AF_INET6)
        return IN6_IS_ADDR_LOOPBACK(&((const sockaddr_in6&)a).sin6_addr);
    return false;
}

void LineIAX2::_openCapture() {  
    // Create some uniqueness in the filename
    char fn[64];
    snprintf(fn, sizeof(fn), "./capture-%u.pcap", (uint32_t)(_clock.timeMs() / 1000));
    _log.info("Opening capture file %s", fn);
    _captureFile.open(fn, std::ios::binary);
    // See https://www.ietf.org/archive/id/draft-gharris-opsawg-pcap-01.html
    // for information about the PCAP file format. 
    // Write the file header
    uint8_t header[24] = { 0 };
    // This magic number indicates that the time is in microseconds
    pack_uint32_be(0xA1B2C3D4, header);
    pack_uint16_be(2, header + 4);
    pack_uint16_be(4, header + 6);
    pack_uint32_be(2048, header + 16);
    // Packets are in IP format
    pack_uint16_be(101, header + 22);
    _captureFile.write((const char*)header, 24);
}

void LineIAX2::_closeCapture() {
    _captureFile.close();
}

void LineIAX2::_captureTxPacket(const uint8_t* b, unsigned len, const sockaddr& toAddr) {
    if (_captureEnabled) {
        if (_addrFamily == AF_INET) {
            sockaddr_storage fromAddr;
            ((sockaddr_in&)fromAddr).sin_addr.s_addr = INADDR_ANY;
            ((sockaddr_in&)fromAddr).sin_port = htons(_iaxListenPort);
            _capturePacket(_clock.timeMs() / (uint64_t)1000, _clock.timeUs() % (uint64_t)1000000, 
                b, len, (const sockaddr&)fromAddr, (const sockaddr&)toAddr);
        }
    }
}

void LineIAX2::_captureRxPacket(const uint8_t* b, unsigned len, const sockaddr& fromAddr) {
    if (_captureEnabled) {
        if (_addrFamily == AF_INET) {
            sockaddr_storage toAddr;
            ((sockaddr_in&)toAddr).sin_addr.s_addr = INADDR_ANY;
            ((sockaddr_in&)toAddr).sin_port = htons(_iaxListenPort);
            _capturePacket(_clock.timeMs() / (uint64_t)1000, _clock.timeUs() % (uint64_t)1000000, 
                b, len, (const sockaddr&)fromAddr, (const sockaddr&)toAddr);
        }
    }
}

void LineIAX2::_capturePacket(uint32_t ts, uint32_t tus, const uint8_t* b, unsigned len, 
    const sockaddr& fromAddr, const sockaddr& toAddr) {
    if (_captureFile.is_open()) {

        // See https://www.ietf.org/archive/id/draft-gharris-opsawg-pcap-01.html
        // for information about the PCAP file format. 
        // Write the file header
        uint8_t header[16] = { 0 };
        pack_uint32_be(ts, header);
        pack_uint32_be(tus, header + 4);
        pack_uint32_be(20 + 8 + len, header + 8);
        pack_uint32_be(20 + 8 + len, header + 12);
        _captureFile.write((const char*)header, 16);

        struct iphdr {
            uint8_t version_and_ihl; 
            uint8_t tos;
            uint16_t tot_len;
            uint16_t id;
            uint8_t flags_and_frag_off_0;
            uint8_t flags_and_frag_off_1;
            uint8_t ttl;
            uint8_t protocol;
            uint16_t check;
            uint32_t saddr;
            uint32_t daddr;
        };

        // Create the IP and UDP headers
        struct iphdr ip_hdr;
        struct udphdr udp_hdr;

        // IP HEADER

        ip_hdr.version_and_ihl = 0x45;    
        ip_hdr.tos = 0;
        // NOTICE: sizeof(hdr) covers both the IP and UDP headers
        ip_hdr.tot_len = htons(20 + 8 + len);
        ip_hdr.id = 0;
        // Don't fragment
        ip_hdr.flags_and_frag_off_0 = 0x40;
        ip_hdr.flags_and_frag_off_1 = 0;
        ip_hdr.ttl = 64;
        // UDP
        ip_hdr.protocol = 0x11;
        // MUST START WITH ZERO TO GET THE CHECKSUM RIGHT
        ip_hdr.check = 0;
        // This is already in network order
        ip_hdr.saddr = ((struct sockaddr_in&)fromAddr).sin_addr.s_addr;
        ip_hdr.daddr = ((struct sockaddr_in&)toAddr).sin_addr.s_addr;

        // UDP HEADER

        // This is already in network order
        udp_hdr.uh_sport = ((struct sockaddr_in&)fromAddr).sin_port; 
        udp_hdr.uh_dport = ((struct sockaddr_in&)toAddr).sin_port; 
        udp_hdr.uh_ulen = htons(8 + len);
        udp_hdr.uh_sum = 0;

        _captureFile.write((const char*)&ip_hdr, 20);
        _captureFile.write((const char*)&udp_hdr, 8);
        _captureFile.write((const char*)b, len);
        _captureFile.flush();
    }
}

// ===== LineIAX2::Call ===================================================

LineIAX2::Call::Call()
:   reTx(reTxSpace, sizeof(reTxSpace)) {  
}

void LineIAX2::Call::reset() {

    resetStats();

    active = false;
    side = Side::SIDE_NONE;
    state = State::STATE_NONE;
    stateStartMs = 0;
    stateTimeoutMs = 0;
    timeoutState = State::STATE_NONE;
    trusted = false;
    isRegistered = false;
    localCallId = 0;
    remoteCallId = 0;
    localStartMs = 0;
    lastElapsedMsDispensed = 0;
    outSeqNo = 0;
    expectedInSeqNo = 0;
    vnakSent = false;
    vnakSeqNo = 0;
    vnakMs = 0;
    vnakRxSeen = false;
    vnakRxSeqNo = 0;
    vnakRxMs = 0;
    vnakRxLogMs = 0;
    vnakRxAnswered = 0;
    vnakRxIgnored = 0;
    vnakRxResent = 0;
    vnakRxMissingLogged = false;
    reTxFullLogMs = 0;
    reTxFullCount = 0;
    lastVoiceFrameElapsedMs = 0;
    localNumber.clear();
    remoteNumber.clear();
    dialNumber.clear();
    lookupHost.clear();
    linkList.clear();
    linkListSent.clear();
    toldUp = false;
    callUser.clear();
    password.clear();
    calltoken.clear();
    memset(publicKeyBin, 0, sizeof(publicKeyBin));
    memset(&peerAddr, 0, sizeof(peerAddr));
    desiredCodec = CODECType::IAX2_CODEC_SLIN_16K;
    codec = CODECType::IAX2_CODEC_UNKNOWN;
    lastFrameRxMs = 0;
    networkDelayEstimateMs = 0;
    _ndi = 0;
    _ndi_1 = 0;
    _nvi = 0;
    _nvi_1 = 0;
    reTx.clear();
    dnsRequestId = 0;
    lastPingSentMs = 0;
    lastPingTimeMs = 0;
    pingCount = 0;
    lastLagMs = 0;
    lastLagrqMs = 0;
    lastRxVoiceFrameMs = 0;
    lastTxVoiceFrameMs = 0;
    _rxSeqErrorCount = 0;
    authMethod = 0;
    authChallenge.clear();
    appClient = false;
    localUser = false;
    localUserIdentity.clear();
    trunk = false;
    trunkChannel = 0;
    backdoor = false;
    authRequired = true;
    authChecked = true;
    appAuthToken[0] = 0;
    appAuthCallsign[0] = 0;
    appAuthRequestId = 0;
    appLogin = false;
    appTokenRequestId = 0;
    appLoginName.clear();
}

void LineIAX2::Call::setState(State s) {
    state = s;
    stateStartMs = clock->timeMs();
    stateTimeoutMs = 0;
    timeoutState = State::STATE_NONE;
}

void LineIAX2::Call::setState(State s, unsigned tms, State ts) {
    setState(s);
    stateTimeoutMs = tms;
    timeoutState = ts;
}

bool LineIAX2::Call::terminateInProcess() const {
    return state == STATE_TERMINATE_REQUESTED ||
        state == STATE_TERMINATE_WAIT ||
        state == STATE_TERMINATED;
}

// #### TODO: THINK ABOUT THE NEGATIVE CASE HERE?
uint32_t LineIAX2::Call::localElapsedMs(Clock& clock) const {
    return clock.time() - localStartMs;
}

// #### TODO: THINK ABOUT THE NEGATIVE CASE HERE?
uint32_t LineIAX2::Call::dispenseElapsedMs(Clock& clock) {
    uint32_t currentTickStartMs = alignToTick(localElapsedMs(clock), AUDIO_TICK_MS);
    // Give out the timestamp that is as close as possible to the
    // start of the tick, but never go backwards.
    lastElapsedMsDispensed = max(lastElapsedMsDispensed + 1, currentTickStartMs);
    return lastElapsedMsDispensed;
}

uint32_t LineIAX2::Call::dispenseElapsedMsForVoice(const Message& msg) {
    uint32_t voiceElapsedMs = alignToTick(msg.getRxMs() - localStartMs, AUDIO_TICK_MS);
    // Give out the timestamp that is as close as possible to the
    // start of the tick, but never go backwards.
    lastElapsedMsDispensed = max(lastElapsedMsDispensed + 1, voiceElapsedMs);
    return lastElapsedMsDispensed;
}

bool LineIAX2::Call::isPeerAddrAndPort(const sockaddr& addr) const {
    if (!isPeerAddr(addr))
        return false;
    if (addr.sa_family == AF_INET)
        return ((const sockaddr_in&)addr).sin_port == ((const sockaddr_in&)peerAddr).sin_port;
    if (addr.sa_family == AF_INET6)
        return ((const sockaddr_in6&)addr).sin6_port == ((const sockaddr_in6&)peerAddr).sin6_port;
    return false;
}

bool LineIAX2::Call::isPeerAddr(const sockaddr& addr) const {
    return equalIPAddr(addr, (const sockaddr&)peerAddr);
    // Changed on 19-Nov-25 after problems on MacOS
    //return ((sockaddr_in&)addr).sin_addr.s_addr == 
    //    ((sockaddr_in&)peerAddr).sin_addr.s_addr;
}

void LineIAX2::Call::resetStats() {
}

void LineIAX2::Call::setNetworkDelayEstimate(unsigned ms, bool first) {
    float nni = ms;
    // On the first ping we lock in first delay value
    if (first == 1) {
        _ndi_1 = nni;
        _nvi_1 = 0;
    }
    // Update moving delay
    _ndi = _nAlpha * _ndi_1 + (1 - _nAlpha) * nni;
    _ndi_1 = _ndi;
    // Update moving variance, not used at the moment
    _nvi = _nAlpha * _nvi_1 + (1 - _nAlpha) * fabs(_ndi - nni);
    _nvi_1 = _nvi;
    networkDelayEstimateMs = _ndi;
}

/**
 * Take care of background, non-time-sensitive operations.
 */
void LineIAX2::Call::oneSecTick(Log& log, Clock& clock, LineIAX2& line) {

    // The PING/LAGRQ is only performed on calls that are fully up.
    // 10-Feb-2026 Bruce saw some problems where the PING was getting 
    // generated before a call had even received the peer's IP address
    // which was creating problems.

    // There's also the issue of terminated calls. The way things are 
    // currently setup the pings will not be sent to calls that are in 
    // the process of terminating.

    if (state == State::STATE_UP) {

        // Need a ping?
        uint32_t pingTargetMs;
        // IMPORTANT: I noticed that sending a ping too early in the 
        // call process resulted in the remote side hanging up.
        // (Seen at 17:01 PM on 16-Nov-2025)
        if (lastPingSentMs == 0)
            pingTargetMs = localStartMs + NORMAL_PING_INTERVAL_MS;
        // We are more agressive at the start to improve our understanding
        // of the network latency of the connection.
        else if (pingCount < 5)
            pingTargetMs = lastPingSentMs + FAST_PING_INTERVAL_MS;
        else 
            pingTargetMs = lastPingSentMs + NORMAL_PING_INTERVAL_MS;

        if (clock.isPast(pingTargetMs)) {
            IAX2FrameFull pingFrame;
            pingFrame.setHeader(localCallId, remoteCallId, 
                dispenseElapsedMs(clock), 
                outSeqNo, expectedInSeqNo, 6, 2);
            line._sendFrameToPeer(pingFrame, *this);
            lastPingSentMs = clock.time();
        }

        // Need a LAGRQ?
        if (clock.isPast(lastLagrqMs + LAGRQ_INTERVAL_MS)) {
            // 6.7.4.  LAGRQ Lag Request Message
            // A LAGRQ is a lag request.  It is sent to determine the lag between
            // two IAX endpoints, including the amount of time used to process a
            // frame through a jitter buffer (if any).  It requires a clock-based
            // time-stamp, and MUST be answered with a LAGRP, which MUST echo the
            // LAGRQ's time-stamp.  The lag between the two peers can be computed on
            // the peer sending the LAGRQ by comparing the time-stamp of the LAGRQ
            // and the time the LAGRP was received.
            // This message does not require any IEs.
            //
            IAX2FrameFull lagrqFrame;
            lagrqFrame.setHeader(localCallId, remoteCallId, 
                dispenseElapsedMs(clock), 
                outSeqNo, expectedInSeqNo, 6, 0x0b);
            line._sendFrameToPeer(lagrqFrame, *this);
            lastLagrqMs = clock.time();
        }
    }

    // Inactive call?
    if (!terminateInProcess()) {
        if (clock.isPast(lastFrameRxMs + INACTIVITY_TIMEOUT_MS)) {
            log.info("Hanging up inactive call %d/%d", 
                localCallId, remoteCallId);
            line._hangupCall(*this);
        }
        else if (reTx.count() > RETRANSMIT_COUNT_LIMIT) {
            log.info("Re-transmit count exceeded on call %d/%d", 
            localCallId, remoteCallId);
            line._hangupCall(*this);
        }
    }

    // Reviewing for defect reported by N2DYI
    // https://github.com/asterisk/asterisk/blob/master/channels/chan_iax2.c#L10651

    reTx.visitAll(
        [this, &context=line, &log, &clock]
        (uint32_t stamp, unsigned, const uint8_t* packet, unsigned packetLen) {
            IAX2FrameFull reTxFrame(packet, packetLen);
            // Retransmit anything that has been hanging around in the buffer
            // for more than a specified period of time.
            const bool shouldTx = GT_MOD32(clock.timeMs(), stamp + RETRANSMIT_INTERVAL_MS);
            if (shouldTx) {
                IAX2FrameFull rf = reTxFrame;
                // Make a copy of the frame with the retransmission flag on and 
                // the expected sequence number adjusted to match reality.
                rf.setRetransmit();
                rf.setISeqNo(expectedInSeqNo);
                // This does a send without putting anything onto the RETX queue
                context._sendFrameToPeer(rf, (const sockaddr&)peerAddr);
            }
        }
    );
}

// The L message with the list of linked nodes
// #### TODO: CONSIDER WHETHER THIS SHOULD BE INITIATED IN BRIDGE?
void LineIAX2::Call::sendLinkList(Clock& clock, LineIAX2& line, bool onlyIfChanged) {

    // NOTE: There is a limit to the number of nodes that can be reported here.
    // Anything above the limit will be quietly dropped.
    const unsigned textBufferCapacity = IAX2FrameFull::MAX_BODY_LEN;
    char textBuffer[textBufferCapacity];

    strcpy(textBuffer, "L ");
    unsigned textBufferLen = 2;

    // Each of the other links and then, as app_rpt does, the nodes that it says
    // are linked to it (so a node sees all of the nodes that it is connected to
    // through this one, not only this one's own links). Not the node that this
    // goes to, or this node, and each node once.
    LinkListBuilder list({ remoteNumber.c_str(), localNumber.c_str() });
    std::vector<const Call*> links;
    const bool allowed = !line._linkListAllowed || line._linkListAllowed(localCallId);
    line._visitActiveCallsIf(
        // Visitor
        [&list, &links](const Call& call) {
            list.add('T', call.remoteNumber.c_str());
            links.push_back(&call);
        },
        // Predicate: as app_rpt does, the other links of the same node (not 
        // the one it goes to, not another node's calls when several share the
        // port, and not the channel calls between hubs). A call to a back door
        // number only hears of the others on that number; the node's other
        // calls hear of those as their own links.
        [this, &line, allowed](const Call& call) {
            if (!allowed || call.localCallId == localCallId || call.trunkChannel != 0)
                return false;
            if (backdoor)
                return call.localNumber == localNumber;
            if (call.localNumber == localNumber)
                return true;
            auto bd = line._backdoorOf.find(call.localNumber.c_str());
            return bd != line._backdoorOf.end() && bd->second == localNumber.c_str();
        }
    );
    for (const Call* c : links)
        list.addBehind('T', c->linkList);
    for (const std::string& item : list.items()) {
        // (anything that doesn't fit is left out)
        if (textBufferLen + item.size() + 1 < textBufferCapacity) {
            strcpy(textBuffer + textBufferLen, item.c_str());
            textBufferLen += item.size();
            textBuffer[textBufferLen++] = ',';
            textBuffer[textBufferLen] = 0;
        }
    }
    // Add terminating null which will cover the last comma (or end the
    // "L " of an empty list)
    if (textBuffer[textBufferLen - 1] == ',')
        textBuffer[textBufferLen - 1] = 0;
    else
        textBuffer[textBufferLen++] = 0;

    if (onlyIfChanged && linkListSent == textBuffer)
        return;
    linkListSent = textBuffer;

    IAX2FrameFull respFrame2;
    respFrame2.setHeader(localCallId, remoteCallId, 
        dispenseElapsedMs(clock), 
        outSeqNo, expectedInSeqNo, FrameType::IAX2_TYPE_TEXT, 0);
    respFrame2.setBody((const uint8_t*)textBuffer, textBufferLen);
    line._sendFrameToPeer(respFrame2, *this);
}

void LineIAX2::Call::tenSecTick(Log& log, Clock& clock, LineIAX2& line) {

    resetStats();

    if (state == Call::State::STATE_UP && line._linkReports)
        sendLinkList(clock, line, false);

    // Clear things out of the retransmit buffer that aren't being acknowledged.
    // IMPORTANT: This shouldn't happen!
    reTx.removeIf(
        [this, &log, &clock]
        (uint32_t stamp, unsigned, const uint8_t* packet, unsigned packetLen) {
            bool remove = LT_MOD32(stamp + INACTIVITY_TIMEOUT_MS, clock.time());
            if (remove) {
                IAX2FrameFull reTxFrame(packet, packetLen);
                log.error("Cleaning retx %u", (unsigned)reTxFrame.getOSeqNo());
            }
            return remove;
        }
    );
}

void LineIAX2::Call::dtmfGen(Log& log, Clock& clock, LineIAX2& line, char symbol) {
    log.info("Call %u sending DTMF %c", localCallId, symbol);
    IAX2FrameFull frame;
    frame.setHeader(localCallId, remoteCallId, 
        dispenseElapsedMs(clock), 
        outSeqNo, expectedInSeqNo, FrameType::IAX2_TYPE_DTMF2, symbol);
    line._sendFrameToPeer(frame, *this);
}

/** 
 * A digit for a node, as app_rpt sends it (it doesn't take DTMF frames from other nodes):
 * D <to> <from> <sequence> <digit> 
 */
void LineIAX2::Call::dtmfText(Log& log, LineIAX2& line, char symbol) {
    log.info("Call %u sending DTMF %c to %s", localCallId, symbol, remoteNumber.c_str());
    char text[128];
    snprintf(text, sizeof(text), "D %s %s %u %c", remoteNumber.c_str(), localNumber.c_str(), 
        ++dtmfSeq, symbol);
    line.sendText(localCallId, text);
}


// ----- Local IAX users ------------------------------------------------------

static std::string md5Hex(const std::string& text) {
    MD5_CTX ctx;
    MD5Init(&ctx);
    MD5Update(&ctx, (unsigned char*)text.c_str(), text.size());
    unsigned char hashed[16];
    char hex[33];
    MD5Final(hashed, &ctx);
    MD5DigestToText(hashed, hex);
    return hex;
}

std::string LineIAX2::callsignOf(const char* callerId) {
    if (!callerId)
        return "";
    while (*callerId == ' ' || *callerId == '"')
        callerId++;
    std::string c;
    for (const char* p = callerId; *p && (isalnum((unsigned char)*p) || *p == '/'); p++)
        c += (char)toupper((unsigned char)*p);
    bool letter = false, digit = false;
    for (char ch : c) {
        if (isalpha((unsigned char)ch)) letter = true;
        if (isdigit((unsigned char)ch)) digit = true;
    }
    if (c.size() < 3 || c.size() > 10 || !letter || !digit)
        return "";
    return c;
}

std::map<std::string, LineIAX2::Registration> LineIAX2::registrations() const {
    std::map<std::string, Registration> r;
    for (const auto& e : _registrations)
        if (_clock.timeMs() < e.second.expiresMs)
            r.insert(e);
    return r;
}

bool LineIAX2::_callTokenWaived(const IAX2FrameFull& frame) {
    char user[33];
    LocalIAXUser u;
    return _localUsers && frame.getIE_str(IEType::IAX2_IE_USERNAME, user, sizeof(user)) &&
        strcmp(user, "radio") != 0 && strcmp(user, APPAUTH_USER) != 0 &&
        _localUsers->find(user, u) && !u.callToken;
}

// A challenge that the hub can make again when it is answered, from the
// caller's address and the half minute it was made in
std::string LineIAX2::_regChallenge(const char* addr, uint64_t bucket) const {
    return md5Hex(_regSalt + "|" + addr + "|" + std::to_string(bucket)).substr(0, 16);
}

/**
 * REGREQ / REGREL from a local IAX user (RFC 5456 6.3): the first comes
 * without an answer and is sent a REGAUTH with a challenge, the second with
 * the MD5 of the challenge and the secret, and is sent a REGACK (or REGREJ).
 * Registering doesn't let a user call: every call gives the secret too. It
 * answers a client that wants to register, and says where it is.
 */
void LineIAX2::_handleRegistration(const IAX2FrameFull& frame, const sockaddr& peerAddr) {

    if (!_localUsers || !_localUsers->any())
        return;
    if (_regSalt.empty()) {
        std::random_device rd;
        _regSalt = std::to_string(rd()) + std::to_string(rd()) + std::to_string(_startTime);
    }

    const bool release = frame.getSubclass() == IAXSubclass::IAX2_SUBCLASS_IAX_REGREL;
    char addr[80];
    formatIPAddrAndPort(peerAddr, addr, sizeof(addr));

    // The reply goes back in the client's own exchange
    auto reply = [&frame](IAXSubclass sub, IAX2FrameFull& f) {
        f.setHeader(1, frame.getSourceCallId(), frame.getTimeStamp(), 
            frame.getISeqNo(), frame.getOSeqNo() + 1, FrameType::IAX2_TYPE_IAX, sub);
    };
    auto reject = [this, &reply, &peerAddr](const char* why) {
        IAX2FrameFull f;
        reply(IAXSubclass::IAX2_SUBCLASS_IAX_REGREJ, f);
        f.addIE_str(IEType::IAX2_IE_CAUSE, why);
        _sendFrameToPeer(f, peerAddr);
    };

    char user[33] = { 0 };
    if (!frame.getIE_str(IEType::IAX2_IE_USERNAME, user, sizeof(user)) || !user[0]) {
        reject("No user name");
        return;
    }
    const uint64_t bucket = (uint64_t)time(0) / 30;

    char answer[40] = { 0 };
    if (!frame.getIE_str(IEType::IAX2_IE_MD5_RESULT, answer, sizeof(answer)) || !answer[0]) {
        // (a challenge for a name that isn't known too: who is a user isn't told)
        IAX2FrameFull f;
        reply(IAXSubclass::IAX2_SUBCLASS_IAX_REGAUTH, f);
        f.addIE_uint16(IEType::IAX2_IE_AUTHMETHODS, 0x02);
        f.addIE_str(IEType::IAX2_IE_CHALLENGE, _regChallenge(addr, bucket).c_str());
        f.addIE_str(IEType::IAX2_IE_USERNAME, user);
        _sendFrameToPeer(f, peerAddr);
        return;
    }

    LocalIAXUser u;
    bool good = false;
    if (_localUsers->find(user, u)) {
        for (uint64_t b : { bucket, bucket - 1 })
            if (strcasecmp(answer, md5Hex(_regChallenge(addr, b) + u.secret).c_str()) == 0)
                good = true;
    }
    if (!good) {
        _log.info("Registration of %s from %s refused", user, addr);
        reject("Registration refused");
        return;
    }

    // Like Asterisk's minregexpire/maxregexpire (60 s and 3600 s)
    uint16_t refresh = 60;
    frame.getIE_uint16(IEType::IAX2_IE_REFRESH, &refresh);
    refresh = std::min<uint16_t>(3600, std::max<uint16_t>(60, refresh));

    // (and the ones that ran out are forgotten)
    for (auto it = _registrations.begin(); it != _registrations.end(); )
        it = _clock.timeMs() >= it->second.expiresMs + 60000 ? _registrations.erase(it) : std::next(it);

    auto it = _registrations.find(user);
    if (release) {
        if (it != _registrations.end()) {
            _log.info("Local user %s is no longer registered (from %s)", user, addr);
            _registrations.erase(it);
        }
        refresh = 0;
    } else {
        char was[80] = { 0 };
        const bool known = it != _registrations.end() && _clock.timeMs() < it->second.expiresMs;
        if (known)
            formatIPAddrAndPort((const sockaddr&)it->second.addr, was, sizeof(was));
        if (!known || strcmp(was, addr) != 0)
            _log.info("Local user %s registered from %s (again every %u s)", user, addr, refresh);
        Registration& r = _registrations[user];
        memset(&r.addr, 0, sizeof(r.addr));
        memcpy(&r.addr, &peerAddr, getIPAddrSize(peerAddr));
        r.expiresMs = _clock.timeMs() + refresh * 1000ULL;
    }

    IAX2FrameFull f;
    reply(IAXSubclass::IAX2_SUBCLASS_IAX_REGACK, f);
    f.addIE_str(IEType::IAX2_IE_USERNAME, user);
    // RFC 5456 8.6.28: the year from 2000, month, day, hour, minute, second / 2
    const time_t now = time(0);
    struct tm t;
    localtime_r(&now, &t);
    f.addIE_uint32(IEType::IAX2_IE_DATETIME, 
        ((uint32_t)(t.tm_year - 100) << 25) | ((uint32_t)(t.tm_mon + 1) << 21) |
        ((uint32_t)t.tm_mday << 16) | ((uint32_t)t.tm_hour << 11) | 
        ((uint32_t)t.tm_min << 5) | ((uint32_t)t.tm_sec >> 1));
    // As Asterisk sends it: the struct sockaddr_in (IPv4)
    if (peerAddr.sa_family == AF_INET)
        f.addIE_raw(IEType::IAX2_IE_APPARENT_ADDR, (const uint8_t*)&peerAddr, sizeof(sockaddr_in));
    f.addIE_uint16(IEType::IAX2_IE_REFRESH, refresh);
    _sendFrameToPeer(f, peerAddr);
}

}
