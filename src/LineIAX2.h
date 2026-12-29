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

#ifdef _WIN32
#include <winsock2.h>
#else
#include <netinet/in.h>
#endif 

#include <functional>
#include <map>
#include <string>
#include <vector>
// ### TEMP
#include <fstream>

#include "kc1fsz-tools/fixedstring.h"
#include "kc1fsz-tools/fixedqueue.h"
#include "kc1fsz-tools/TaggedBuffer.h"

#include "Line.h"
#include "IAX2Util.h"
#include "IAX2FrameFull.h"
#include "Message.h"
#include "MessageConsumer.h"

namespace kc1fsz {

class Log;
class Clock;

/**
 * And interface used for authorizing numbers in a few contexts
 */
class NumberAuthorizer {
public:

    /**
     * @returns true if the number is authorized
     */
    virtual bool isAuthorized(const char* nodeNumber) const = 0;
};

/**
 * A support interface for LineIAX2. Abstracts the process of resolving
 * a node number's address in a local registry (i.e. before going out
 * to DNS to use the public registry). Presumably this would be used
 * private nodes.
 */
namespace amp { class PrivateNodes; }

class LocalRegistry {
public:
    /**
     * @param targetNumber The node number being called
     * @param targetIAXURI The explicit IAX URI of the target

     * @returns true if the number is listed in the local registry.
     * If found, the targetIAXURI is filled in.
     */
    virtual bool lookup(const char* targetNumber, fixedstring& targetIAXURI) = 0;
};

/** 
 * Used for local authentication of inbound connections to private nodes.
 */
class LocalAuthenticator {
public:

    virtual fixedstring getSecret(const char* targetNode, const char* username) const = 0;
};

/**
 * A user that logs in with its own name and secret (MD5), like a [user] in
 * Asterisk's iax.conf: an IAX client (a phone app, iaxRpt, DVSwitch Mobile in
 * IAX mode...) that calls a node directly, without App Authentication.
 */
struct LocalIAXUser {
    std::string secret;
    // Who the user is on the node (the greeting, the link list, the logs). Empty:
    // the callsign in the caller ID (for a login that several people share)
    std::string callsign;
    // With the caller ID's callsign, only these are let in (empty: any)
    std::vector<std::string> callsigns;
    // The nodes that the user may call (empty: all of them)
    std::vector<std::string> nodes;
    // Off for clients that can't do call tokens (Asterisk's requirecalltoken=no)
    bool callToken = true;
};

/**
 * Where the local IAX users come from. find() and any() are called from the
 * LineIAX2's own thread.
 */
class LocalIAXUsers {
public:
    virtual bool any() = 0;
    virtual bool find(const char* name, LocalIAXUser& user) = 0;
};

/**
 * Used to validate AllStarLink "App Authentication" (ASL002) tokens. An app
 * (ex: RepeaterPhone, DVSwitch Mobile) obtains a one-time token from the ASL 
 * API and passes "TOKEN/CALLSIGN" in the CALLING_NAME IE. The node asks the 
 * ASL API whether the token is valid for that callsign.
 *
 * Implementations MUST NOT block. LineIAX2 polls getResult() from its event
 * loop.
 *
 * See: https://github.com/AllStarLink/Standards/blob/main/ASL002-App_Authentication.md
 */
class AppAuthValidator {
public:

    enum class Status { PENDING, VALID, INVALID };

    virtual ~AppAuthValidator() = default;

    /**
     * Starts an asynchronous validation.
     * @param callsign May be empty (legacy WebTransceiver token).
     * @returns false if the request could not be started.
     */
    virtual bool requestValidation(unsigned requestId, const char* token, 
        const char* callsign) = 0;

    /**
     * @param validatedCallsign Filled in with the callsign returned by the
     *   ASL API on success.
     * @returns PENDING until the validation is complete. Once VALID/INVALID
     *   has been returned the request is forgotten.
     */
    virtual Status getResult(unsigned requestId, fixedstring& validatedCallsign) = 0;

    /**
     * Indicates that we are no longer interested in the result.
     */
    virtual void cancel(unsigned requestId) = 0;
};

/**
 * Gets AllStarLink App Authentication (ASL002) tokens for outbound calls, so that
 * a program that has no node number of its own (an AllStarLink account's call sign
 * and password instead) can call nodes the way an app does: as the IAX user 
 * allstar-public, with TOKEN/CALLSIGN in the CALLING_NAME IE. A token is good for
 * one call.
 *
 * Implementations MUST NOT block. LineIAX2 polls getToken() from its event loop.
 */
class AppTokenSource {
public:

    enum class Status { PENDING, OK, FAILED };

    virtual ~AppTokenSource() = default;

    /**
     * Starts asking for a token.
     * @returns false if the request could not be started.
     */
    virtual bool requestToken(unsigned requestId) = 0;

    /**
     * @param tokenOrWhy The token (OK), or why there isn't one (FAILED).
     * @returns PENDING until the request is done. Once OK/FAILED has been 
     *   returned the request is forgotten.
     */
    virtual Status getToken(unsigned requestId, std::string& tokenOrWhy) = 0;

    /**
     * Indicates that we are no longer interested in the result.
     */
    virtual void cancel(unsigned requestId) = 0;
};

/**
 * An implementation of the Line interface that communicates with
 * IAX2 stations via UDP. 
 */
class LineIAX2 : public Line {
public:

    class Call;

    /**
     * @param consumer This is the sink interface that received messages
     * will be sent to. VERY IMPORTANT: Audio frames will not have been 
     * de-jittered before they are passed to this sink. 
     * @param destAuthorizer An interface that is used to validate the 
     * DESTINATIONS of incoming calls. In other words, this can 
     * control what numbers this channel will ACCEPT calls to. Not
     * to be confused with validation of the caller (that is handled
     * internally).
     * @param sourceAuthorizer An interface that is used to validate the 
     * SOURCES of incoming calls. In other words, this can 
     * control what numbers this channel will ACCEPT calls from. 
     * @param publicUser The IAX2 user sent for calls to public nodes.
     */
    LineIAX2(Log& log, Log& traceLog, Clock& clock, int lineId, MessageConsumer& consumer,
        NumberAuthorizer* destAuthorizer, NumberAuthorizer* sourceAuthorizer, 
        LocalRegistry* locReg, LocalAuthenticator* locAuth,
        unsigned destLineId, const char* publicUser,
        LineIAX2::Call* callSpace, unsigned callSpaceLen);
    ~LineIAX2();

    /**
     * Controls the root of the DNS queries that are used to resolve IP addresses
     * and lookup public keys. Defaults to "allstarlink.org"
     */
    void setASLDNSRoot(const char* dnsRoot);

    /** 
     * Controls whether a regular poke is issued. This would generally be used 
     * to keep a UDP hole punch open.
     */
    void setPokeEnabled(bool b) { _pokeEnabled = b; }

    /**
     * This flag enables to extended capabilities:
     * 1. If a POKE message has a TARGET_ADDR then the POKE is forwarded on
     *    to the designated address.
     * 2. If a POKE message has a TARGET_ADDR2 then the PONG that is generated
     *    will use that value as the TARGET_ADDR.
     * 3. If a PONG message has a TARGET_ADDR then the PONG is forwarded on
     *    to the designated address.
     */
    void setDirectedPokeEnabled(bool b) { _supportDirectedPoke = b; }

    /**
     * The address and port in xx.xx.xx.xx:yyyy (IPv4) or [xx:xx:xx:xx]:yyyy (IPv6)
     * format.
     */
    void setPokeAddr(const char* addrAndPort);
    
    // #### TODO: MAKE THIS A LIST
    void setPokeNodeNumber(const char* nodeNumber);

    /**
     * Sets the official callsign. Will be used for authentication mechanisms that 
     * require this.
     */
    void setCallSign(const char* callSign);

    /**
     * Sets the private ED25519 seed. This is a 64-byte ASCII hex string.
     */
    void setPrivateKey(const char* privateKeyHex);

    /**
     * Sets whether authentication is required for inbound calls.
     */
    void setAuthenticationRequired(bool ar) { _authenticationRequired = ar; }

    /**
     * Sets whether authentication is checked for inbound calls. There
     * are cases where we might want to check authentication even it it isn't
     * required.
     */
    void setAuthenticationChecked(bool ac) { _authenticationChecked = ac; }

    /**
     * Trunks between Ampersand hubs (shared channels). Calls that log in as
     * this user are checked with this secret (MD5), whatever the 
     * authentication mode. Channel calls (called number "<node>+ch<N>") are
     * only accepted from the spokes listed, and only if acceptChannels (this
     * hub is a core). An empty user or secret turns trunks off.
     */
    void setTrunk(const std::string& user, const std::string& secret,
        const std::vector<std::string>& spokes, bool acceptChannels) {
        _trunkUser = user; _trunkSecret = secret; _trunkSpokes = spokes; 
        _acceptTrunkChannels = acceptChannels;
    }

    /**
     * Splits "506317+ch2" into "506317" and 2.
     * @returns The channel, 0 if there is none (the number is left as it is),
     *   or -1 if the suffix is malformed.
     */
    static int splitTrunkChannel(std::string& number);

    /**
     * Several nodes on one port: the calls to (and from) this node number go
     * to this line (its Bridge). Numbers that aren't set go to the default
     * line given to the constructor.
     */
    void setNodeLine(const std::string& nodeNumber, unsigned lineId) { _nodeLines[nodeNumber] = lineId; }
    /**
     * A back door number of a node (also given to setNodeLine()): its calls are
     * in that node's conference, but only hear of the other calls to the back
     * door number in their link lists; the node's other calls hear of them as
     * their own links.
     */
    void setBackdoor(const std::string& number, const std::string& node) { _backdoorOf[number] = node; }
    bool isBackdoor(const std::string& number) const { return _backdoorOf.count(number) > 0; }
    /** A node's own authentication mode: 0 the line's, 1 open, 2 required. */
    void setNodeAuthMode(const std::string& node, int mode) { _nodeAuth[node] = mode; }
    /** Private nodes (rpt.conf's [nodes]): called at their URI, let in from their host. */
    void setPrivateNodes(amp::PrivateNodes* p) { _privateNodes = p; }

    /**
     * Local IAX users (LocalIAXUser): they log in with their own name and
     * secret, call one of the nodes and are known by their callsign. They can
     * also register (REGREQ), so that a client that registers is answered.
     */
    void setLocalUsers(LocalIAXUsers* u) { _localUsers = u; }

    /**
     * The callsign in a caller ID ("N2DYI", "n2dyi Dustin", "N2DYI-P"): the
     * first word, in capitals, up to anything that isn't a letter, a digit or
     * '/'. Empty when it doesn't look like a callsign (a letter and a digit, 3
     * to 10 characters).
     */
    static std::string callsignOf(const char* callerId);

    struct Registration {
        sockaddr_storage addr;
        uint64_t expiresMs = 0;
    };
    // The local users registered now, by name
    std::map<std::string, Registration> registrations() const;

    /**
     * Who may connect to which node (allow/deny lists): asked for each 
     * incoming call once the caller is authenticated, before it is accepted.
     * Not asked for trunk calls.
     * @param localNode Our node that was called.
     * @param app An app user (who is its call sign), or a node (who is its number).
     * @returns False (and why) to refuse the call.
     */
    /**
     * Sends a TEXT message on a call (ex: "L T2000,T2001", what an ASL node 
     * says it is linked to). Mostly for tests.
     * @returns False if there is no such call.
     */
    bool sendText(unsigned localCallId, const char* text);

    /**
     * Whether each call is told what else the node is linked to every 10 s
     * ("L" text, as app_rpt does). On by default; tests that say it 
     * themselves turn it off.
     */
    void setLinkReports(bool on) { _linkReports = on; }
    /**
     * Which calls are told of the others (by local call ID, asked each time). The rest get an 
     * empty list. Not set: all of them.
     */
    void setLinkListAllowed(std::function<bool(unsigned)> allowed) { _linkListAllowed = std::move(allowed); }
    /** 
     * Tell the links about the ones that come and go, and pass on what they say about theirs, 
     * as app_rpt does ("T" texts: CONNECTED and REMDISC). Off by default. 
     */
    void setLinkTelemetry(bool on) { _linkTelemetry = on; }

    using Admission = std::function<bool(const std::string& localNode, bool app, 
        const std::string& who, std::string& why)>;
    void setAdmission(Admission a) { _admission = a; }

    /**
     * Enables AllStarLink "App Authentication" (ASL002) for inbound calls. 
     * Calls that arrive with the IAX USERNAME "allstar-public" are challenged 
     * with MD5 using the well-known secret "allstar" (same as the ASL3 
     * [allstar-public] iax.conf stanza) and then the TOKEN/CALLSIGN in the 
     * CALLING_NAME is checked with the validator. As in the ASL3 dialplan,
     * the CALLING_NUMBER carries the node number being connected to.
     *
     * If the app authentication fails (bad MD5, invalid token, or the token 
     * can't be validated) the call is always rejected, whatever the node 
     * authentication settings are. 
     *
     * @param v The validator, or null to disable app authentication. When 
     *   disabled, "allstar-public" calls are rejected.
     */
    void setAppAuthValidator(AppAuthValidator* v) { _appAuthValidator = v; }

    /**
     * App login (ASL002, outbound): calls to nodes by number (and to explicit 
     * allstar-public@ targets) go as an app, with a token from the source for 
     * this AllStarLink call sign. Private nodes, local users and other explicit
     * IAX users are called as before. A null source (or no call sign) turns it
     * off: node mode.
     */
    void setAppLogin(AppTokenSource* source, const char* callsign);
    bool isAppLogin() const { return _appTokenSource != nullptr && !_appLoginCall.empty(); }

    /**
     * Opens the network connection for in/out traffic for this line.
     *  
     * NOTE: At the moment listening happens on all local interfaces.
     *
     * @param listenFamily - Either AF_INET or AF_INET6
     * @param listenPort
     * @returns 0 if the open was successful.
     */
    int open(short addrFamily, int listenPort);

    /**
     * Resets all calls as a side-effect.
     */
    void close();

    /**
     * Calls the target node. This will use either (a) the explicit target
     * information (b) the local registry (c) DNS to convert the target 
     * public node number to an IP address/port.
     * 
     * @param targetNode Can be a node number or an explicit target address 
     *   in the format of: user@address:port/number,password
     * @returns 0 on success, -4 target syntax error, -1 call already active,
     *   -2 max call limit exceeded, -5 address format error.
     * 
     */
    int call(const char* localNumber, const char* targetNode,
        CODECType desiredCodec = CODECType::IAX2_CODEC_UNKNOWN);

    /**
     * Drops the target node number.
     * @returns 0 On success, -1 on failure (not found)
     */
    int drop(const char* localNumber, const char* targetNumber);

    int dropCall(unsigned callId);

    /**
     * Drops all connections that aren't marked as permanent.
     */
    void dropAllNonPermanent();

    /**
     * Drops all outbound connections.
     */
    void dropAllOutbound();

    void setTrace(bool a) { _trace = a; }
    void setCapture(bool a) { _captureEnabled = a; }

    /**
     * The sizes asked for the IAX socket's receive and send buffers, for a
     * server with many calls (0 leaves the system's default receive buffer,
     * and the built-in 512 KB send buffer). Call before open(). The kernel
     * caps them at net.core.rmem_max / wmem_max: open() logs what it got.
     */
    void setSocketBuffers(unsigned rxBytes, unsigned txBytes) {
        _rxSocketBufferAsk = rxBytes; _txSocketBufferAsk = txBytes;
    }

    unsigned getActiveCalls() const;

    void processManagementCommand(const char* msg);
   
    /**
     * @returns The name of who is talking on the other side of the 
     * designated call.
     */
    fixedstring getRemoveTalkerName(unsigned localCallId);

    // ----- Line/MessageConsumer-----------------------------------------------------

    virtual void consume(const Message& m);

    // ----- Runnable -------------------------------------------------------

    virtual bool run2();
    virtual void audioRateTick(uint32_t tickTimeMs);
    virtual void oneSecTick();
    virtual void tenSecTick();

    /**
     * This function is called by the EventLoop to collect the list of file 
     * descriptors that need to be monitored for asynchronous activity.
     */
    virtual int getPolls(pollfd* fds, unsigned fdsCapacity);

    // There is one instance of this call for each active call on the Channel.
    // This is where all of the call-specific state should live.

    class Call {
    public:

        Call();

        void init(LineIAX2* l, Clock* c) {
            line = l;
            clock = c;
        }

        enum State {
            STATE_NONE,
            // (CALLER) Waiting to trigger a DNS SRV query to locate target node
            STATE_LOOKUP_REQUESTED,
            // (CALLER) Waiting for the DNS SRV response
            STATE_LOOKUP_WAIT_0,
            // (CALLER) Waiting for the DNS A response when locating target node
            STATE_LOOKUP_WAIT_1,
            // (CALLER) The lookup process failed
            STATE_LOOKUP_FAILED,
            // Go into this state when ready to start initiating a call
            STATE_INITIATION_REQUESTED,
            // (CALLER) After a NEW has been sent and waiting for a response
            STATE_WAITING,
            // (CALLER) Never got a response to the NEW
            STATE_WAITING_TIMEOUT,
            // (CALLER) App login: waiting for the AllStarLink token for the NEW
            STATE_APPTOKEN_WAIT,
            // (CALLER) App login: no token (wrong password, no answer...)
            STATE_APPTOKEN_FAILED,
            // (CALLED) Need to to send out the DNS request to get the caller's public key
            STATE_AUTH_REQUESTED_0a,
            // (CALLED) Sent out the DNS request to get the caller's public key
            STATE_AUTH_WAIT_0b,
            // (CALLED) Need to send out a DNS request to get caller's registered IP
            STATE_AUTH_REQUESTED_0c,
            // (CALLED) Sent out a DNS request to get caller's registered IP
            STATE_AUTH_WAIT_0d,
            // Sent out the AUTHREQ challenge and waiting for the response
            STATE_AUTHREP_WAIT_1,
            // (CALLED) App caller passed MD5, need to start the token validation
            STATE_APPAUTH_REQUESTED,
            // (CALLED) Waiting for the app token validation result
            STATE_APPAUTH_WAIT,
            // (CALLED) App token validation failed or timed out
            STATE_APPAUTH_FAILED,
            // All validations complete, clear to send accept
            STATE_CALLER_VALIDATED,
            // (CALLER) Have received the ACCEPT, waiting for the ANSWER
            STATE_LINKED,
            // Normal operation
            STATE_UP,
            // A !!DISCONNECT!! has been sent to the peer, if nothing happens
            // in a few seconds then we go to proactive HANGUP
            STATE_DISCONNECT_WAIT,
            // Request to send a HANGUP request and go into termination
            STATE_HANGUP_REQUESTED, 
            // This is the state that requests a termination. 
            STATE_TERMINATE_REQUESTED,
            // This is a state that we enter to shutdown a connection.
            // We stay here for a short time to allow the retransmission of any 
            // unACKd messages. Once the retransmit buffer empties the connection
            // is closed.
            STATE_TERMINATE_WAIT,
            // This is the final state
            STATE_TERMINATED
        };

        enum Side {
            SIDE_NONE,
            SIDE_CALLER,
            SIDE_CALLED
        };

        LineIAX2* line = 0;
        Clock* clock = 0;
        bool active = false;
        Side side = Side::SIDE_NONE;
        State state = State::STATE_NONE;
        uint64_t stateStartMs = 0;
        unsigned stateTimeoutMs = 0;
        State timeoutState = State::STATE_NONE;
        bool trusted = false;
        bool isRegistered = false;
        unsigned localCallId = 0;
        unsigned remoteCallId = 0;
        uint32_t localStartMs = 0;
        // Used by dispenseElapsed() function. 
        uint32_t lastElapsedMsDispensed = 0;
        uint8_t outSeqNo = 0;
        uint8_t expectedInSeqNo = 0;
        // TODO: CLARIFY RX/TX
        uint32_t lastVoiceFrameElapsedMs = 0;
        fixedstring localNumber;
        fixedstring remoteNumber;
        // The number that is asked for at the far end, when it isn't remoteNumber
        // (a private node whose URI has another number). Otherwise empty.
        fixedstring dialNumber;
        // The host name being looked up, if the address given for the call has one
        std::string lookupHost;
        fixedstring callUser;
        fixedstring password;
        fixedstring calltoken;
        // Optional, used when an inbound caller should be authenticated using
        // a public/private key pair.
        fixedstring callingName;
        // This is the ED5519 public key in binary format
        unsigned char publicKeyBin[32] = {};
        sockaddr_storage peerAddr;
        uint64_t desiredCodecs = 0;

        // Relevant when we are initiating the call
        CODECType desiredCodec = CODECType::IAX2_CODEC_SLIN_16K;
        // This is the CODEC that was actually assigned to the call
        CODECType codec = CODECType::IAX2_CODEC_UNKNOWN;

        int authMethod = 0;
        fixedstring authChallenge;
        // App Authentication (ASL002). These are plain arrays since the 
        // token (64 hex characters) doesn't fit in a fixedstring.
        bool appClient = false;
        // A local IAX user (LocalIAXUser) and who it is on the node
        bool localUser = false;
        fixedstring localUserIdentity;
        // A trunk call between Ampersand hubs (logged in as the trunk user), and
        // for a channel call the channel (0: the main trunk call, or not a trunk)
        bool trunk = false;
        unsigned trunkChannel = 0;
        // The called number is a back door of a node
        bool backdoor = false;
        // The far end's last link list ("L" text, without the "L "): the nodes
        // linked to it, which go into what the node's other calls are told
        std::string linkList;
        // The last link list that was sent to it
        std::string linkListSent;
        // The others were told that it is up
        bool toldUp = false;
        // Sends it the list of linked nodes (the L text)
        void sendLinkList(Clock& clock, LineIAX2& line, bool onlyIfChanged);
        // How this call is authenticated (the called node's mode, or the line's)
        bool authRequired = true;
        bool authChecked = true;
        char appAuthToken[65] = { 0 };
        char appAuthCallsign[65] = { 0 };
        unsigned appAuthRequestId = 0;
        // App login (outbound, see setAppLogin()): the call goes as an app; the
        // token request, and TOKEN/CALLSIGN for the NEW once there is a token
        bool appLogin = false;
        unsigned appTokenRequestId = 0;
        std::string appLoginName;

        uint32_t lastFrameRxMs = 0;
        
        // Used to smooth/estimate network delay
        int32_t networkDelayEstimateMs = 0;
        float _ndi = 0;
        float _ndi_1 = 0;
        float _nvi = 0;
        float _nvi_1 = 0;
        const float _nAlpha = 0.75;

        // Here is where outbound frames are stored in case
        // they are needed for retransmission later.
        // #### TODO: CENTRALIZE THIS SO IT CAN BE SHARED ACROSS LINES
        // Room for everything that can be waiting for an ACK before the call is
        // given up (RETRANSMIT_COUNT_LIMIT frames): 48K linear voice frames are ~1.9 KB
        // and a big link list ~2.5 KB. A frame that doesn't fit can never be sent 
        // again, and a peer that lost it asks for it (VNAK) until the call ends.
        uint8_t reTxSpace[40 * 1024];
        TaggedBuffer reTx;

        // Used to track which DNS response ID we are waiting for
        uint16_t dnsRequestId = 0;
        uint32_t lastPingSentMs = 0;
        int32_t lastPingTimeMs = 0;
        unsigned pingCount = 0;

        // This is used for tracking LAGRQ/LAGRP latency
        int32_t lastLagMs = 0;
        uint32_t lastLagrqMs = 0;
        const uint32_t LAGRQ_INTERVAL_MS = 10 * 1000;

        uint64_t lastRxVoiceFrameMs = 0;
        uint64_t lastTxVoiceFrameMs = 0;
        // The number of times we have received an out-of-sequence message
        unsigned _rxSeqErrorCount = 0;
        // The last VNAK sent: the sequence number it asked for and when.
        // One VNAK is enough for a gap (see VNAK_INTERVAL_MS).
        bool vnakSent = false;
        uint8_t vnakSeqNo = 0;
        uint32_t vnakMs = 0;
        // VNAKs from the peer: the last one answered (another for the same frame
        // within VNAK_INTERVAL_MS isn't), and what the log says about them, every
        // VNAK_LOG_MS at most
        bool vnakRxSeen = false;
        uint8_t vnakRxSeqNo = 0;
        uint32_t vnakRxMs = 0;
        uint32_t vnakRxLogMs = 0;
        unsigned vnakRxAnswered = 0;
        unsigned vnakRxIgnored = 0;
        unsigned vnakRxResent = 0;
        bool vnakRxMissingLogged = false;
        // The retransmit buffer was full: logged every VNAK_LOG_MS at most
        uint32_t reTxFullLogMs = 0;
        unsigned reTxFullCount = 0;
        
        void reset();

        void setState(State state);
        void setState(State state, unsigned timeoutMs, State timeoutState);
        void oneSecTick(Log& log, Clock& clock, LineIAX2& line);
        void tenSecTick(Log& log, Clock& clock, LineIAX2& line);
        bool terminateInProcess() const;

        /**
         * @returns The milliseconds since the start of the call, based on
         * the local clock. The reference point is established at the 
         * start of the call.
         */
        uint32_t localElapsedMs(Clock& clock) const;

        /**
         * These functions give out the call elapsed time-stamp that should be 
         * put into the message header.
         *
         * The alignment is significant for voice frames since we want them 
         * to go out with time-stamps of 20, 40, 60, 80, ....
         *
         * However, if a non-voice timestamp is dispensed in the 20ms window 
         * we will not give out an earlier time just to achieve alignment.
         *
         * @return The milliseconds elapsed since the start of the call, with the 
         * ability to request to have the time aligned on the current 20ms boundary.
         */
        uint32_t dispenseElapsedMs(Clock& clock);
        uint32_t dispenseElapsedMsForVoice(const Message& msg);

        void incrementExpectedInSeqNo() {
            // This is a one-byte number that is expected to wrap.
            expectedInSeqNo++;
        }

        /**
         * @return true if the address specified matches the peer of 
         * this call.
         */
        bool isPeerAddr(const sockaddr& addr) const;
        /**
         * Like isPeerAddr(), but the port must match as well. Needed when the
         * call is identified by the peer's call number (mini frames), since two
         * peers behind the same IP address can use the same call number.
         */
        bool isPeerAddrAndPort(const sockaddr& addr) const;

        void resetStats();

        void setNetworkDelayEstimate(unsigned ms, bool first = false);

        void dtmfGen(Log& log, Clock& clock, LineIAX2& line, char symbol);
        void dtmfText(Log& log, LineIAX2& line, char symbol);
        unsigned dtmfSeq = 0;
    };

    friend class Call;

private:

    Log& _log;
    Log& _traceLog;
    Clock& _clock;
    const unsigned _busId;
    MessageConsumer& _bus;
    // An interface used to validate wether a call to a target number
    // should be allowed.
    NumberAuthorizer* _destAuthorizer = 0;
    // Used to determine whether the source number is allowed
    NumberAuthorizer* _sourceAuthorizer = 0;
    // Used to resolve outbound targets using a local file
    LocalRegistry* _locReg = 0;
    // Used to authenticate incoming calls to private nodes
    LocalAuthenticator* _locAuth = 0;
    std::map<std::string, unsigned> _nodeLines;
    std::map<std::string, std::string> _backdoorOf;
    std::map<std::string, int> _nodeAuth;
    amp::PrivateNodes* _privateNodes = nullptr;
    LocalIAXUsers* _localUsers = nullptr;
    std::map<std::string, Registration> _registrations;
    // Makes the registration challenges (nothing is kept until they are answered)
    std::string _regSalt;
    static bool _isLoopback(const sockaddr& a);
    bool _linkReports = true;
    std::function<bool(unsigned)> _linkListAllowed;
    bool _linkTelemetry = false;
    // Those that were sent lately, so none goes round in a loop
    std::map<std::string, uint32_t> _telemetrySent;
    /** @param from The call that it is about, or that it came from. It doesn't go there. */
    void _sendTelemetry(const Call& from, const std::string& text);
    void _linkTold(Call& call, bool up);
    // What the link lists are made of, the last time it was looked at
    size_t _linkListsHash = 0;
    Admission _admission;
    unsigned _destLineFor(const Call& call) const;
    unsigned _destLineForNumber(const char* localNumber) const;
    std::string _trunkUser;
    std::string _trunkSecret;
    std::vector<std::string> _trunkSpokes;
    bool _acceptTrunkChannels = false;
    // Used to validate ASL App Authentication tokens (optional)
    AppAuthValidator* _appAuthValidator = 0;
    unsigned _appAuthRequestIdCounter = 1;
    // App login (outbound): see setAppLogin()
    AppTokenSource* _appTokenSource = nullptr;
    std::string _appLoginCall;
    unsigned _appTokenRequestIdCounter = 1;
    // The line that all messages are directed to
    const unsigned _destLineId;
    const fixedstring _publicUser;
    // The startup time of this line. Mostly used for generating unique
    // tokens.
    const uint32_t _startTime;

    // Official callsign
    char _callSign[16];
    // This is an ED25519 private key in ASCII Hex format (exactly 64 characters)
    char _privateKeyHex[65];
    // The DNS root used for the ASL system
    char _aslDnsRoot[32] = { "allstarlink.org" };
    // The DNS root used to get public keys from ampr.org
    char _amprDnsRoot[32] = { "ampr.org" };

    // The IP address family used for this connection. Either AF_INET
    // or AF_INET6.
    short _addrFamily = 0;
    // The UDP port number used to receive IAX packet
    int _iaxListenPort = 0;
    // The UDP socket on which IAX messages are received/sent
    int _iaxSockFd = -1;
    // The size of the transmit buffer as reported by the kernel
    unsigned _txSocketBufferSize = 0;
    // The socket's transmit buffer was >75% full: logged once a second at most
    uint32_t _txBufferLogMs = 0;
    unsigned _txBufferFullCount = 0;
    // What setSocketBuffers() asked for (0 = the default)
    unsigned _rxSocketBufferAsk = 0;
    unsigned _txSocketBufferAsk = 0;

    // Used to assign unique IDs to the calls.  Starting at 100
    // because call ID 1 may have special significance on 
    // initial connection.
    int _localCallIdCounter = 20;

    Call* const _calls;
    const unsigned _maxCalls;

    // Enables detailed network tracing
    bool _trace = false;
    // The UDP socket with which DNS calls are made
    int _dnsSockFd = -1;
    // Used for generating unique IDs for DNS requests
    unsigned int _dnsRequestIdCounter = 1;
    // Diagnostics    
    unsigned _invalidCallPacketCounter = 0;
    // Controls wether the CALLTOKEN protocol must be used to validate source IP
    bool _authorizeWithCalltoken = true;
    // Determines whether an authentication step is required
    bool _authenticationRequired = true;
    // Determines whether authentication is checked. This might be used for stations
    // (like the parrot) where the authentication is validated but not required.
    bool _authenticationChecked = true;

    bool _pokeEnabled = false;
    char _pokeAddr[65];
    bool _supportDirectedPoke = false;
    // #### TODO: MAKE THIS A LIST
    char _pokeNodeNumber[17];

    bool _captureEnabled = false;
    std::ofstream _captureFile;

    /**
     * Drops all calls that match the predicate.
     * @returns The number of calls dropped
     */
    unsigned _dropIf(std::function<bool(const Call& call)> pred);

    void _progressCalls();
    void _progressCall(Call& call);
    void _progressCaller(Call& call);
    void _progressCallee(Call& call);

    /**
     * @return true if there might be more work to be done
     */
    bool _processInboundIAXData();
    void _processReceivedIAXPacket(const uint8_t* buf, unsigned bufLen, 
        const sockaddr& peerAddr, uint32_t stampMs);
    void _processMiniFrame(const uint8_t* buf, unsigned bufLen, const sockaddr& peerAddr, 
        uint32_t stampMs);
    void _processFullFrame(const uint8_t* buf, unsigned bufLen, const sockaddr& peerAddr, 
        uint32_t stampMs);
    void _processFullFrameInCall(const IAX2FrameFull& frame, Call& call, 
        uint32_t stampMs);

    void _sendACK(uint32_t timeStamp, Call& call); 
    void _sendREJECT(uint16_t destCall, const sockaddr& peerAddr, const char* cause);
    void _peerInfo(const Call& call, PayloadCallStart& payload);

    /**
     * Sends a REJECT inside of an existing call and starts the termination.
     */
    void _rejectCall(Call& call, const char* cause);

    /**
     * Sends an MD5 AUTHREQ challenge to the caller and waits for the AUTHREP.
     * call.password must already contain the shared secret.
     */
    void _sendMD5AuthReq(Call& call);
    void _handleRegistration(const IAX2FrameFull& frame, const sockaddr& peerAddr);
    std::string _regChallenge(const char* addr, uint64_t bucket) const;
    bool _callTokenWaived(const IAX2FrameFull& frame);

    /**
     * Reads a CODEC IE pair (32-bit and 64-bit versions). See
     * resolveCodecIEs() for the rules about which version is used.
     * @param legacyAmpersand Optional, set to true if the 64-bit version
     *   was present and disagreed with the 32-bit version.
     * @returns true if either was found
     */
    static bool _getCodecIE(const IAX2FrameFull& frame, uint8_t wideId,
        uint8_t narrowId, uint64_t* codecs, bool* legacyAmpersand = 0);

    /**
     * Sends a TEXT !!DISCONNECT!! to the peer. If nothing happens after a few seconds
     * we go into the hangup process.
     */
    void _disconnectCall(Call& call);

    /**
     * Sends an IAX HANGUP and starts the tear-down process.
     */
    void _hangupCall(Call& call);

    /**
     * Puts the call in terminate mode. The call will 
     * continue to be active long enough for the peer
     * to request any needed re-transmissions.
     */
    void _terminateCall(Call& call);
    // ### TODO: NEED TO DESIGNATE CALL
    void _dtmfGen(char symbol);
    // Generates a signal message for a call failure and publishes it 
    // onto the bus. 
    void _publishCallFailed(const char* localNumber, const char* remoteNumber, 
        const char* msg);

    /**
     * Sends a frame to the call peer. Also deals with call management:
     * 1. The frame is saved in case a retransmit is needed.
     * 2. If necessary, the outbound sequence number is incremented.
     */
    void _sendFrameToPeer(const IAX2FrameFull& frame, Call& call);
    void _sendFrameToPeer(const IAX2FrameFull& frame, const sockaddr& peerAddr);
    void _sendFrameToPeer(const uint8_t* frame, unsigned frameSize, const sockaddr& peerAddr);

    int _sendDNSRequestSRV(uint16_t requestId, const char* name);
    int _sendDNSRequestA(uint16_t requestId, const char* name);
    int _sendDNSRequestTXT(uint16_t requestId, const char* name);
    int _sendDNSRequest(const uint8_t* dnsPacket, unsigned dnsPacketLen);

    /**
     * @return true if there might be more work to be done
     */
    bool _processInboundDNSData();
    void _processReceivedDNSPacket(const uint8_t* buf, unsigned bufLen, const sockaddr& peerAddr);
    void _processDNSResponseSRV(Call& call, const uint8_t* buf, unsigned bufLen);
    void _processDNSResponseA(Call& call, const uint8_t* buf, unsigned bufLen);
    void _processDNSResponsePublicKey(Call& call, const uint8_t* buf, unsigned bufLen);

    int _allocateCallIx();   

    void _visitActiveCallsIf(std::function<void(LineIAX2::Call& call)> visitor,
        std::function<bool(const LineIAX2::Call& call)> predicate);
    void _visitActiveCallsIf(std::function<void(const LineIAX2::Call& call)> visitor, 
        std::function<bool(const LineIAX2::Call& call)> predicate) const;

    void _openCapture();
    void _closeCapture();
    void _captureTxPacket(const uint8_t* b, unsigned len, const sockaddr& peerAddr);
    void _captureRxPacket(const uint8_t* b, unsigned len, const sockaddr& peerAddr);
    void _capturePacket(uint32_t ts, uint32_t tus, const uint8_t* b, unsigned len, 
        const sockaddr& fromAddr, const sockaddr& toAddr);

    /**
     * This is the method that does the actual cryptographic validation. This may be
     * implemented differently on different platforms.
     */
    static bool _isValidEd25519Signature(const uint8_t* sigBin, const char* challengeTxt,
        const uint8_t* publicKeyBin);

    /**
     * This takes a token and signs it.
     */
    static void _signEd25519(uint8_t* sig, const char* token, const char* privateKeyHex);
};

}
