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

#include <netinet/in.h>

#include <cstdint>
#include <deque>
#include <future>
#include <mutex>
#include <string>
#include <vector>

#include "Line.h"
#include "Transcoder_GSM.h"

namespace kc1fsz {

class Log;
class Clock;
class MessageConsumer;

    namespace amp {

class EchoLinkDirectory;
class NodeLists;

/**
 * EchoLink stations, as calls into one node (the private node that EchoLink
 * has of its own, linked to the conference like any other node).
 *
 * - UDP 5198 (audio, info and chat text) and 5199 (RTCP: SDES, BYE).
 * - A station that sends an SDES is let in if it is in the directory at that
 *   address, the node's allow/deny lists let it (its node number or call
 *   sign) and there's room.
 * - Its node number is 3 and its EchoLink number in 6 digits (as ASL does):
 *   3012345. A call to such a number (ilink 3, *3) connects out to it.
 * - Audio is GSM, 4 frames (80 ms) to a packet; each 20 ms frame goes to the
 *   conference as it would from an IAX call.
 * - Chat from one station goes to the others (and to the log); "echolink
 *   chat" sends some.
 *
 * Runs on the loop thread; command() is the only thing other threads call.
 */
class LineEchoLink : public Line {
public:

    struct Config {
        // Ours, ex: N0CALL-L
        std::string call;
        // In the SDES after the call sign
        std::string name;
        // The private node
        std::string node;
        // What stations are shown when they connect
        std::string info;
        unsigned maxStations = 10;
        std::string bindAddr;
        // The control port is the next one
        int audioPort = 5198;
        // How long a connect out waits for the station to answer
        unsigned connectTimeoutSec = 30;
        // Dropped after this long without hearing from it
        unsigned rxTimeoutSec = 60;
    };

    LineEchoLink(Log& log, Clock& clock, unsigned busId, MessageConsumer& bus,
        unsigned destLineId, EchoLinkDirectory& dir, NodeLists* lists);
    ~LineEchoLink();

    int open(const Config& config);

    /** 
     * Asked about a station that calls, by its node number, after the lists 
     * (false and why: it isn't let in).
     */
    using Admission = std::function<bool(const std::string& node, std::string& why)>;
    void setAdmission(Admission a) { _admission = std::move(a); }
    void close();

    // Runnable2
    int getPolls(pollfd* fds, unsigned fdsCapacity) override;
    bool run2() override;
    void audioRateTick(uint32_t tickTimeMs) override;
    void oneSecTick() override;

    // MessageConsumer
    void consume(const Message& msg) override;

    /**
     * "status", "stations", "connect <number|call>", "drop <call|number>",
     * "chat <text>", "find <number|call>". Thread-safe (done on the loop
     * thread; waits up to 2 s for it).
     */
    std::string command(const std::vector<std::string>& args, bool canChange);

    /** 3 and the EchoLink number in 6 digits: 3012345. */
    static std::string nodeNumber(unsigned id);
    /** The EchoLink number in a node number like that. */
    static bool echoLinkId(const std::string& node, unsigned& id);

private:

    struct Station {
        bool active = false;
        bool connected = false;
        bool outbound = false;
        bool callStarted = false;
        unsigned callId = 0;
        in_addr addr {};
        std::string ip;
        std::string call;
        std::string name;
        unsigned id = 0;
        std::string node;
        uint64_t startMs = 0;
        uint64_t lastRxMs = 0;
        uint64_t lastSdesMs = 0;
        // Receive: the origin times of the frames (they follow the local clock
        // from the start of each talk spurt, the way IAX timestamps do)
        uint32_t callStartTime = 0;
        bool spurt = false;
        uint16_t spurtSeq = 0;
        uint32_t spurtOrigMs = 0;
        uint64_t lastAudioRxMs = 0;
        // Transmit: frames waiting to fill a packet
        uint8_t tx[4 * 33];
        unsigned txCount = 0;
        uint16_t txSeq = 0;
        uint64_t lastTxFrameMs = 0;
    };

    void _readAudio();
    void _readCtrl();
    void _onSdes(const uint8_t* buf, unsigned len, const sockaddr_in& from);
    void _onBye(const sockaddr_in& from);
    void _onAudio(Station& s, const uint8_t* buf, unsigned len);
    void _onText(Station& s, const std::string& text);
    void _connect(const std::string& target, const char* requestedBy);
    void _start(Station& s);
    void _end(Station& s, const char* why, bool sayBye);
    void _sendSdes(Station& s);
    void _sendBye(const in_addr& addr);
    void _sendInfo(Station& s);
    void _sendChat(Station& s, const std::string& from, const std::string& text);
    void _sendTo(int fd, int port, const in_addr& addr, const uint8_t* buf, unsigned len);
    void _flushTx(Station& s);
    void _callFailed(const std::string& target, const char* why);
    void _countChanged();
    Station* _byIp(const std::string& ip);
    Station* _byCallId(unsigned callId);
    Station* _free();
    unsigned _activeCount() const;
    bool _admits(const std::string& node, const std::string& call, std::string& why) const;
    std::string _doCommand(const std::vector<std::string>& args, bool canChange);

    Log& _log;
    Clock& _clock;
    const unsigned _busId;
    MessageConsumer& _bus;
    const unsigned _destLineId;
    EchoLinkDirectory& _dir;
    NodeLists* _lists;
    Admission _admission;
    Config _config;
    int _audioFd = -1;
    int _ctrlFd = -1;
    std::vector<Station> _stations;
    unsigned _nextCallId = 1;
    // A GSM frame of silence (to fill out the last packet of a transmission)
    uint8_t _silentFrame[33];
    Transcoder_GSM _gsm;

    struct Cmd {
        std::vector<std::string> args;
        bool canChange;
        std::promise<std::string> result;
    };
    std::mutex _cmdMutex;
    std::deque<Cmd> _cmds;
};

    }
}
