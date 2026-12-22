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

#include <netinet/in.h>

#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include "kc1fsz-tools/DTMFDetector2.h"

#include "Line.h"

namespace kc1fsz {

class Log;
class Clock;
class MessageConsumer;

    namespace amp {

/**
 * A USRP partner (DVSwitch's Analog_Bridge, a USRP client) as one call into a
 * node, as ASL3's chan_usrp is an rxchannel of a node.
 *
 * - UDP: packets are taken on one port (rxPort, Analog_Bridge's txPort) and
 *   sent to the partner at another (txPort, Analog_Bridge's rxPort).
 * - A packet is a 32 byte header ("USRP", then seq, memory, keyup, talkgroup,
 *   type, mpxid, reserved: 32 bit, big endian but the type, which is the
 *   computer's order, little endian, as chan_usrp and DVSwitch have it).
 * - Voice: 160 samples of 16 bit linear at 8 kHz (20 ms), keyup 1. A packet
 *   with keyup 0 is the end of a transmission (and so is no voice for a
 *   moment). Out: the same, and a header with keyup 0 when the node stops.
 * - Text: DVSwitch's metadata, the SET_INFO TLV (tag 8: DMR ID, repeater ID,
 *   talk group, slot, color code, call sign or {"call":..,"name":..}), says
 *   who is talking: it is the call's talker ID. Other text is logged. Out: a
 *   SET_INFO with the hub's talker (its call sign or node number) within a
 *   second of the start of a transmission, and when the talker changes.
 * - DTMF: DTMF packets, and tones in the audio (as chan_usrp with DTMF
 *   decoding on), are the call's DTMF (commands: *3, *0N, ...).
 * - The call is permanent: it isn't a link (not in the links lists, not
 *   dropped), as a node's own radio.
 *
 * Runs on the loop thread; status() is the only thing other threads call.
 */
class LineUsrp : public Line {
public:

    struct Config {
        // The node that it is a call into
        std::string node;
        // What the call is known as (in "calls", the logs)
        std::string name = "usrp";
        // The partner
        std::string host = "127.0.0.1";
        int txPort = 0;
        // Where packets are taken (empty: 127.0.0.1 for a partner on this
        // computer, as chan_usrp, otherwise every address)
        std::string bindAddr;
        int rxPort = 0;
        // DTMF tones in the audio are commands
        bool dtmf = true;
        // The hub's talker goes to the partner (SET_INFO)
        bool metadata = true;
    };

    // USRP packet types (chan_usrp has the first three, DVSwitch all of them)
    enum Type : uint32_t {
        TYPE_VOICE = 0,
        TYPE_DTMF = 1,
        TYPE_TEXT = 2,
        TYPE_PING = 3,
        TYPE_TLV = 4,
        TYPE_VOICE_ADPCM = 5,
        TYPE_VOICE_ULAW = 6
    };
    static const unsigned HEADER_SIZE = 32;
    static const unsigned VOICE_SIZE = 320;
    static const uint8_t TLV_TAG_SET_INFO = 8;

    LineUsrp(Log& log, Clock& clock, unsigned busId, MessageConsumer& bus, unsigned destLineId);
    ~LineUsrp();

    /** @returns 0 if the port could be had */
    int open(const Config& config);
    void close();

    int getPolls(pollfd* fds, unsigned fdsCapacity) override;
    bool run2() override;
    void audioRateTick(uint32_t tickTimeMs) override;
    void oneSecTick() override;

    void consume(const Message& msg) override;

    /** What it is doing, for "usrp" (thread-safe) */
    std::string status() const;

    // ----- Packets (public for the tests) -------------------------------------

    struct Header {
        uint32_t seq = 0;
        uint32_t memory = 0;
        uint32_t keyup = 0;
        uint32_t talkgroup = 0;
        uint32_t type = 0;
        uint32_t mpxid = 0;
        uint32_t reserved = 0;
    };
    static void putHeader(uint8_t* buf, const Header& h);
    static bool getHeader(const uint8_t* buf, unsigned len, Header& h);

    struct Info {
        uint32_t dmrId = 0;
        uint32_t repeaterId = 0;
        uint32_t talkgroup = 0;
        uint8_t slot = 0;
        uint8_t colorCode = 0;
        std::string call;
        std::string name;
    };
    /** A SET_INFO TLV (the body of a text packet) */
    static unsigned makeSetInfo(uint8_t* buf, unsigned cap, const Info& info);
    static bool parseSetInfo(const uint8_t* buf, unsigned len, Info& info);

private:

    void _read();
    void _onPacket(const uint8_t* buf, unsigned len);
    void _onVoice(const Header& h, const uint8_t* pcm, unsigned len);
    void _onText(const uint8_t* body, unsigned len);
    void _dtmf(char symbol);
    void _start();
    void _unkey(const char* why);
    void _sendTalkerId();
    void _sendUnkey();
    void _sendInfo(const std::string& talker);
    void _send(const uint8_t* buf, unsigned len);
    void _updateStatus();

    Log& _log;
    Clock& _clock;
    const unsigned _busId;
    MessageConsumer& _bus;
    const unsigned _destLineId;
    Config _config;
    int _fd = -1;
    sockaddr_in _peer {};
    bool _started = false;
    uint32_t _callStartTime = 0;

    // Receiving
    bool _rxKeyed = false;
    uint64_t _lastVoiceMs = 0;
    uint32_t _spurtOrigMs = 0;
    unsigned _spurtFrames = 0;
    uint32_t _rxSeq = 0;
    bool _rxSeqKnown = false;
    std::string _rxTalker;
    std::string _rxTalkerSent;
    uint64_t _lastTalkerSentMs = 0;
    std::string _lastRxInfoLogged;
    DTMFDetector2 _dtmfDetector;
    std::string _lastStranger;

    // Sending
    uint32_t _txSeq = 0;
    bool _txKeyed = false;
    uint64_t _lastTxMs = 0;
    std::string _txTalker;
    std::string _txTalkerSent;
    bool _txWarned = false;

    // Counts
    uint64_t _rxPackets = 0, _txPackets = 0, _rxLost = 0, _rxBad = 0;
    uint64_t _lastRxAnyMs = 0;

    mutable std::mutex _statusMutex;
    std::string _status;
};

    }
}
