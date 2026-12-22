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
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>

#include "kc1fsz-tools/Common.h"
#include "kc1fsz-tools/Clock.h"
#include "kc1fsz-tools/Log.h"

#include "amp/Ampersand.h"
#include "IAX2Util.h"
#include "LineUsrp.h"
#include "Message.h"
#include "MessageConsumer.h"

using namespace std;

namespace kc1fsz {
    namespace amp {

// The call's number for the bridge
static const unsigned CALL_ID = 1;
// No voice for this long is the end of a transmission (a partner that didn't
// send keyup 0: chan_usrp's MAX_RXKEY_TIME is about the same)
static const unsigned RX_UNKEY_MS = 200;
// No audio from the node for this long and the partner is told it's over (the
// node unkeys itself first, this is in case it doesn't)
static const unsigned TX_UNKEY_MS = 200;
// The talker is told to the node this often while it talks
static const unsigned TALKER_REFRESH_MS = 1000;

static void put32be(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v;
}

static uint32_t get32be(const uint8_t* p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static uint32_t get32le(const uint8_t* p) {
    return ((uint32_t)p[3] << 24) | ((uint32_t)p[2] << 16) | ((uint32_t)p[1] << 8) | p[0];
}

// Printable text only (it goes into the log and into talker IDs)
static string clean(const string& s, size_t max) {
    string o;
    for (char c : s)
        if (isprint((unsigned char)c) && o.size() < max)
            o += c;
    while (!o.empty() && o.back() == ' ')
        o.pop_back();
    size_t i = 0;
    while (i < o.size() && o[i] == ' ')
        i++;
    return o.substr(i);
}

// A string value from a small, flat JSON object ({"call":"N0CALL","name":"Bob"})
static string jsonField(const string& j, const char* key) {
    const string k = string("\"") + key + "\"";
    size_t p = j.find(k);
    if (p == string::npos)
        return "";
    p = j.find(':', p + k.size());
    if (p == string::npos)
        return "";
    p = j.find('"', p);
    if (p == string::npos)
        return "";
    const size_t e = j.find('"', p + 1);
    return e == string::npos ? "" : j.substr(p + 1, e - p - 1);
}

// ----- Packets ----------------------------------------------------------------

void LineUsrp::putHeader(uint8_t* buf, const Header& h) {
    memcpy(buf, "USRP", 4);
    put32be(buf + 4, h.seq);
    put32be(buf + 8, h.memory);
    put32be(buf + 12, h.keyup);
    put32be(buf + 16, h.talkgroup);
    // (the type is in the computer's order in chan_usrp and DVSwitch: little
    // endian)
    buf[20] = (uint8_t)h.type; buf[21] = (uint8_t)(h.type >> 8);
    buf[22] = (uint8_t)(h.type >> 16); buf[23] = (uint8_t)(h.type >> 24);
    put32be(buf + 24, h.mpxid);
    put32be(buf + 28, h.reserved);
}

bool LineUsrp::getHeader(const uint8_t* buf, unsigned len, Header& h) {
    if (len < HEADER_SIZE || memcmp(buf, "USRP", 4) != 0)
        return false;
    h.seq = get32be(buf + 4);
    h.memory = get32be(buf + 8);
    h.keyup = get32be(buf + 12);
    h.talkgroup = get32be(buf + 16);
    h.type = get32le(buf + 20);
    // (one that sends it big endian)
    if (h.type > 0xffff && get32be(buf + 20) <= 0xffff)
        h.type = get32be(buf + 20);
    h.mpxid = get32be(buf + 24);
    h.reserved = get32be(buf + 28);
    return true;
}

unsigned LineUsrp::makeSetInfo(uint8_t* buf, unsigned cap, const Info& info) {
    // Tag, length, then: DMR ID (3), repeater ID (4), talk group (3), slot (1),
    // color code (1), the call sign and its null
    const string call = info.call.substr(0, 64);
    const unsigned valueLen = 3 + 4 + 3 + 1 + 1 + (unsigned)call.size() + 1;
    if (2 + valueLen > cap || valueLen > 255)
        return 0;
    uint8_t* p = buf;
    *p++ = TLV_TAG_SET_INFO;
    *p++ = (uint8_t)valueLen;
    *p++ = (uint8_t)(info.dmrId >> 16); *p++ = (uint8_t)(info.dmrId >> 8); *p++ = (uint8_t)info.dmrId;
    put32be(p, info.repeaterId); p += 4;
    *p++ = (uint8_t)(info.talkgroup >> 16); *p++ = (uint8_t)(info.talkgroup >> 8); *p++ = (uint8_t)info.talkgroup;
    *p++ = info.slot;
    *p++ = info.colorCode;
    memcpy(p, call.c_str(), call.size() + 1);
    p += call.size() + 1;
    return (unsigned)(p - buf);
}

bool LineUsrp::parseSetInfo(const uint8_t* buf, unsigned len, Info& info) {
    if (len < 14 || buf[0] != TLV_TAG_SET_INFO)
        return false;
    info = Info();
    info.dmrId = ((uint32_t)buf[2] << 16) | ((uint32_t)buf[3] << 8) | buf[4];
    info.repeaterId = get32be(buf + 5);
    info.talkgroup = ((uint32_t)buf[9] << 16) | ((uint32_t)buf[10] << 8) | buf[11];
    info.slot = buf[12];
    info.colorCode = buf[13];
    if (len > 14) {
        const string s((const char*)buf + 14, strnlen((const char*)buf + 14, len - 14));
        if (!s.empty() && s[0] == '{') {
            info.call = clean(jsonField(s, "call"), 32);
            info.name = clean(jsonField(s, "name"), 32);
        } else
            info.call = clean(s, 32);
    }
    return true;
}

// ----- The line -----------------------------------------------------------------

LineUsrp::LineUsrp(Log& log, Clock& clock, unsigned busId, MessageConsumer& bus,
    unsigned destLineId)
:   _log(log), _clock(clock), _busId(busId), _bus(bus), _destLineId(destLineId),
    // (80 samples: 10 ms at 8 kHz, as LineRadio)
    _dtmfDetector(clock, BLOCK_SIZE_8K / 2) {
}

LineUsrp::~LineUsrp() {
    close();
}

int LineUsrp::open(const Config& config) {
    close();
    _config = config;

    // The partner
    addrinfo hints {};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    addrinfo* res = nullptr;
    if (getaddrinfo(_config.host.c_str(), nullptr, &hints, &res) != 0 || !res) {
        _log.error("USRP %s: can't find the address of %s", _config.node.c_str(), _config.host.c_str());
        return -1;
    }
    _peer = *(sockaddr_in*)res->ai_addr;
    _peer.sin_port = htons((uint16_t)_config.txPort);
    freeaddrinfo(res);

    // Where packets are taken: as chan_usrp, only on 127.0.0.1 for a partner on
    // this computer
    char peerIp[INET_ADDRSTRLEN];
    inet_ntop(AF_INET, &_peer.sin_addr, peerIp, sizeof(peerIp));
    string bindAddr = _config.bindAddr;
    if (bindAddr.empty())
        bindAddr = strncmp(peerIp, "127.", 4) == 0 ? "127.0.0.1" : "0.0.0.0";
    _config.bindAddr = bindAddr;

    _fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (_fd < 0)
        return -1;
    sockaddr_in a {};
    a.sin_family = AF_INET;
    a.sin_port = htons((uint16_t)_config.rxPort);
    if (inet_pton(AF_INET, bindAddr.c_str(), &a.sin_addr) != 1) {
        _log.error("USRP %s: %s isn't an address to listen on", _config.node.c_str(), bindAddr.c_str());
        close();
        return -1;
    }
    if (bind(_fd, (sockaddr*)&a, sizeof(a)) != 0) {
        _log.error("USRP %s: can't use UDP port %d on %s (%s)", _config.node.c_str(),
            _config.rxPort, bindAddr.c_str(), strerror(errno));
        close();
        return -1;
    }
    fcntl(_fd, F_SETFL, fcntl(_fd, F_GETFL, 0) | O_NONBLOCK);

    // (two lines: the log cuts long ones)
    _log.info("USRP %s: \"%s\", in on %s:%d, out to %s:%d%s%s%s",
        _config.node.c_str(), _config.name.c_str(), bindAddr.c_str(), _config.rxPort,
        peerIp, _config.txPort, _config.host == peerIp ? "" : " (",
        _config.host == peerIp ? "" : _config.host.c_str(), _config.host == peerIp ? "" : ")");
    _log.info("USRP %s: DTMF tones in its audio are commands: %s; the talker goes to it: %s",
        _config.node.c_str(), _config.dtmf ? "yes" : "no", _config.metadata ? "yes" : "no");
    _updateStatus();
    return 0;
}

void LineUsrp::close() {
    if (_fd >= 0) {
        if (_txKeyed)
            _sendUnkey();
        ::close(_fd);
        _fd = -1;
    }
}

int LineUsrp::getPolls(pollfd* fds, unsigned fdsCapacity) {
    if (_fd < 0)
        return 0;
    if (fdsCapacity < 1)
        return -1;
    fds[0].fd = _fd;
    fds[0].events = POLLIN;
    return 1;
}

bool LineUsrp::run2() {
    _read();
    return false;
}

// The call starts when the loop runs (the bridge is listening by then), and
// lasts as long as the program
void LineUsrp::_start() {
    _started = true;
    _callStartTime = _clock.time();
    PayloadCallStart p;
    strcpyLimited(p.localNumber, _config.node.c_str(), sizeof(p.localNumber));
    strcpyLimited(p.remoteNumber, _config.name.c_str(), sizeof(p.remoteNumber));
    p.codec = CODECType::IAX2_CODEC_SLIN_8K;
    p.bypassJitterBuffer = false;
    p.startMs = _callStartTime;
    p.originated = true;
    p.permanent = true;
    p.sourceAddrValidated = true;
    inet_ntop(AF_INET, &_peer.sin_addr, p.peerIp, sizeof(p.peerIp));
    p.peerPort = (uint16_t)_config.txPort;
    MessageWrapper msg(Message::Type::SIGNAL, Message::SignalType::CALL_START,
        sizeof(p), (const uint8_t*)&p, 0, _clock.time());
    msg.setSource(_busId, CALL_ID);
    msg.setDest(_destLineId, Message::UNKNOWN_CALL_ID);
    _bus.consume(msg);
}

// ----- Receiving ------------------------------------------------------------------

void LineUsrp::_read() {
    if (_fd < 0)
        return;
    uint8_t buf[1500];
    for (unsigned k = 0; k < 32; k++) {
        sockaddr_in from {};
        socklen_t fl = sizeof(from);
        const ssize_t n = recvfrom(_fd, buf, sizeof(buf), 0, (sockaddr*)&from, &fl);
        if (n <= 0)
            return;
        // Only the partner (a listener on every address gets anyone's packets)
        if (from.sin_addr.s_addr != _peer.sin_addr.s_addr &&
            !(ntohl(_peer.sin_addr.s_addr) >> 24 == 127 && ntohl(from.sin_addr.s_addr) >> 24 == 127)) {
            char ipb[INET_ADDRSTRLEN];
            inet_ntop(AF_INET, &from.sin_addr, ipb, sizeof(ipb));
            if (_lastStranger != ipb) {
                _lastStranger = ipb;
                _log.info("USRP %s: packets from %s, which isn't %s, are ignored",
                    _config.node.c_str(), ipb, _config.host.c_str());
            }
            continue;
        }
        _onPacket(buf, (unsigned)n);
    }
}

void LineUsrp::_onPacket(const uint8_t* buf, unsigned len) {
    Header h;
    if (!getHeader(buf, len, h)) {
        _rxBad++;
        return;
    }
    _rxPackets++;
    _lastRxAnyMs = _clock.timeMs();
    // (chan_usrp's check: the sequence numbers go up one by one)
    if (_rxSeqKnown && h.seq != _rxSeq && h.seq != 0 && _rxSeq != 0)
        _rxLost += (h.seq > _rxSeq && h.seq - _rxSeq < 1000) ? h.seq - _rxSeq : 0;
    _rxSeq = h.seq + 1;
    _rxSeqKnown = true;

    const uint8_t* body = buf + HEADER_SIZE;
    const unsigned bodyLen = len - HEADER_SIZE;
    switch (h.type) {
    case TYPE_VOICE:
        _onVoice(h, body, bodyLen);
        break;
    case TYPE_TEXT:
    case TYPE_TLV:
        if (bodyLen > 0)
            _onText(body, bodyLen);
        break;
    case TYPE_DTMF:
        // The digits in the body
        for (unsigned i = 0; i < bodyLen && body[i]; i++)
            if (strchr("0123456789*#ABCD", toupper(body[i])))
                _dtmf((char)toupper(body[i]));
        break;
    case TYPE_PING:
        break;
    default:
        // (ADPCM and mu-law voice aren't taken, as chan_usrp: Analog_Bridge
        // sends 16 bit linear unless told otherwise)
        _rxBad++;
        break;
    }
}

void LineUsrp::_onVoice(const Header& h, const uint8_t* pcm, unsigned len) {
    if (len == VOICE_SIZE) {
        if (!_started)
            _start();
        const uint64_t nowMs = _clock.timeMs();
        if (!_rxKeyed) {
            _rxKeyed = true;
            // (on the 20 ms grid, after the last transmission's frames)
            const uint32_t last = _spurtOrigMs + _spurtFrames * 20;
            _spurtOrigMs = std::max(((_clock.time() - _callStartTime) / 20) * 20, last + 20);
            _spurtFrames = 0;
            _rxTalkerSent.clear();
        }
        _lastVoiceMs = nowMs;
        // Little endian here, big endian for the bridge (IAX2's 16 bit linear)
        uint8_t be[VOICE_SIZE];
        int16_t samples[BLOCK_SIZE_8K];
        for (unsigned i = 0; i < BLOCK_SIZE_8K; i++) {
            samples[i] = unpack_int16_le(pcm + i * 2);
            pack_int16_be(samples[i], be + i * 2);
        }
        MessageWrapper msg(Message::Type::AUDIO, CODECType::IAX2_CODEC_SLIN_8K, VOICE_SIZE,
            be, _spurtOrigMs + _spurtFrames * 20, _clock.time());
        msg.setSource(_busId, CALL_ID);
        msg.setDest(_destLineId, Message::UNKNOWN_CALL_ID);
        _bus.consume(msg);
        _spurtFrames++;
        // The talker (once the audio is there: the bridge takes it then)
        if (!_rxTalker.empty() && (_rxTalkerSent != _rxTalker ||
            _clock.isPastWindow(_lastTalkerSentMs, TALKER_REFRESH_MS)))
            _sendTalkerId();
        if (_config.dtmf) {
            _dtmfDetector.processBlock(samples);
            _dtmfDetector.processBlock(samples + BLOCK_SIZE_8K / 2);
            if (_dtmfDetector.isDetectionPending())
                _dtmf(_dtmfDetector.popDetection().vsc.symbol);
        }
    }
    else if (len != 0)
        _rxBad++;
    if (h.keyup == 0 && _rxKeyed)
        _unkey("unkeyed");
}

void LineUsrp::_unkey(const char*) {
    _rxKeyed = false;
    MessageEmpty msg(Message::Type::SIGNAL, Message::SignalType::RADIO_UNKEY,
        _spurtOrigMs + _spurtFrames * 20, _clock.time());
    msg.setSource(_busId, CALL_ID);
    msg.setDest(_destLineId, Message::UNKNOWN_CALL_ID);
    _bus.consume(msg);
    // (who talks next says so again)
    _rxTalker.clear();
}

void LineUsrp::_sendTalkerId() {
    _rxTalkerSent = _rxTalker;
    _lastTalkerSentMs = _clock.timeMs();
    MessageWrapper msg(Message::Type::SIGNAL, Message::SignalType::CALL_TALKERID,
        _rxTalker.size() + 1, (const uint8_t*)_rxTalker.c_str(), 0, _clock.time());
    msg.setSource(_busId, CALL_ID);
    msg.setDest(_destLineId, Message::UNKNOWN_CALL_ID);
    _bus.consume(msg);
}

void LineUsrp::_onText(const uint8_t* body, unsigned len) {
    Info info;
    if (parseSetInfo(body, len, info)) {
        // Who is talking: the call sign, or the DMR ID
        string talker = info.call;
        if (talker.empty() && info.dmrId)
            talker = to_string(info.dmrId);
        if (!info.name.empty() && !talker.empty())
            talker += " " + info.name;
        _rxTalker = talker.substr(0, 32);
        char d[160];
        snprintf(d, sizeof(d), "%s%s%s, DMR ID %u, talk group %u, slot %u",
            info.call.empty() ? "(no call sign)" : info.call.c_str(),
            info.name.empty() ? "" : " ", info.name.c_str(),
            (unsigned)info.dmrId, (unsigned)info.talkgroup, (unsigned)info.slot);
        if (_lastRxInfoLogged != d) {
            _lastRxInfoLogged = d;
            _log.info("USRP %s: talker %s", _config.node.c_str(), d);
        }
        if (_rxKeyed && !_rxTalker.empty())
            _sendTalkerId();
        return;
    }
    // Other text (as chan_usrp, only text, not binary)
    const string s = clean(string((const char*)body, strnlen((const char*)body, len)), 200);
    if (!s.empty())
        _log.info("USRP %s: text: %s", _config.node.c_str(), s.c_str());
}

void LineUsrp::_dtmf(char symbol) {
    if (!_started)
        _start();
    _log.info("USRP %s: DTMF %c", _config.node.c_str(), symbol);
    PayloadDtmfPress p;
    p.symbol = symbol;
    MessageWrapper msg(Message::Type::SIGNAL, Message::SignalType::DTMF_PRESS,
        sizeof(p), (const uint8_t*)&p, 0, _clock.time());
    msg.setSource(_busId, CALL_ID);
    msg.setDest(_destLineId, Message::UNKNOWN_CALL_ID);
    _bus.consume(msg);
}

// ----- Sending --------------------------------------------------------------------

void LineUsrp::_send(const uint8_t* buf, unsigned len) {
    if (_fd < 0)
        return;
    if (sendto(_fd, buf, len, 0, (const sockaddr*)&_peer, sizeof(_peer)) < 0) {
        if (!_txWarned) {
            _txWarned = true;
            _log.info("USRP %s: can't send to %s:%d (%s)", _config.node.c_str(),
                _config.host.c_str(), _config.txPort, strerror(errno));
        }
    } else {
        _txPackets++;
        _txWarned = false;
    }
}

void LineUsrp::_sendUnkey() {
    _txKeyed = false;
    uint8_t pkt[HEADER_SIZE];
    Header h;
    h.seq = _txSeq++;
    h.type = TYPE_VOICE;
    putHeader(pkt, h);
    _send(pkt, sizeof(pkt));
}

void LineUsrp::_sendInfo(const string& talker) {
    _txTalkerSent = talker;
    if (!_config.metadata || talker.empty())
        return;
    uint8_t pkt[HEADER_SIZE + 128];
    Info info;
    info.call = talker;
    const unsigned n = makeSetInfo(pkt + HEADER_SIZE, sizeof(pkt) - HEADER_SIZE, info);
    if (n == 0)
        return;
    Header h;
    h.seq = _txSeq++;
    h.type = TYPE_TEXT;
    putHeader(pkt, h);
    _send(pkt, HEADER_SIZE + n);
}

void LineUsrp::consume(const Message& msg) {
    if (msg.getType() == Message::Type::AUDIO) {
        if (msg.getFormat() != CODECType::IAX2_CODEC_SLIN_8K || msg.size() != VOICE_SIZE)
            return;
        // A new transmission: who it is goes when the node says (within a 
        // second: the last one's may be someone else)
        if (!_txKeyed) {
            _txKeyed = true;
            _txTalkerSent.clear();
        }
        _lastTxMs = _clock.timeMs();
        uint8_t pkt[HEADER_SIZE + VOICE_SIZE];
        Header h;
        h.seq = _txSeq++;
        h.keyup = 1;
        h.type = TYPE_VOICE;
        putHeader(pkt, h);
        for (unsigned i = 0; i < BLOCK_SIZE_8K; i++)
            pack_int16_le(unpack_int16_be(msg.body() + i * 2), pkt + HEADER_SIZE + i * 2);
        _send(pkt, sizeof(pkt));
    }
    else if (msg.isSignal(Message::SignalType::RADIO_UNKEY_GEN)) {
        if (_txKeyed)
            _sendUnkey();
    }
    else if (msg.isSignal(Message::SignalType::CALL_TALKERID)) {
        // The hub's talker (every second while the node sends audio)
        const string t = clean(string((const char*)msg.body(),
            strnlen((const char*)msg.body(), msg.size())), 32);
        _txTalker = t;
        if (_txKeyed && t != _txTalkerSent)
            _sendInfo(t);
    }
}

void LineUsrp::audioRateTick(uint32_t) {
    if (!_started && _fd >= 0)
        _start();
    const uint64_t now = _clock.timeMs();
    if (_rxKeyed && now - _lastVoiceMs > RX_UNKEY_MS)
        _unkey("no voice");
    if (_txKeyed && now - _lastTxMs > TX_UNKEY_MS)
        _sendUnkey();
}

void LineUsrp::oneSecTick() {
    _updateStatus();
}

void LineUsrp::_updateStatus() {
    char peerIp[INET_ADDRSTRLEN];
    inet_ntop(AF_INET, &_peer.sin_addr, peerIp, sizeof(peerIp));
    const uint64_t now = _clock.timeMs();
    char b[1024];
    snprintf(b, sizeof(b),
        "USRP for node %s, the call \"%s\"\n"
        "  Taking packets on %s port %d, sending to %s (%s) port %d\n"
        "  Receiving: %s, %llu packets%s, %llu lost, %llu not understood\n"
        "  Sending: %s, %llu packets\n"
        "  Talker from it: %s\n"
        "  Talker sent to it: %s\n"
        "  DTMF tones in its audio: %s; the hub's talker sent to it: %s\n",
        _config.node.c_str(), _config.name.c_str(),
        _config.bindAddr.c_str(), _config.rxPort, _config.host.c_str(), peerIp, _config.txPort,
        _rxKeyed ? "keyed" : "not keyed", (unsigned long long)_rxPackets,
        _lastRxAnyMs ? (" (last " + to_string((now - _lastRxAnyMs) / 1000) + " s ago)").c_str() : " (none yet)",
        (unsigned long long)_rxLost, (unsigned long long)_rxBad,
        _txKeyed ? "keyed" : "not keyed", (unsigned long long)_txPackets,
        _lastRxInfoLogged.empty() ? "none" : _lastRxInfoLogged.c_str(),
        _txTalkerSent.empty() ? "none" : _txTalkerSent.c_str(),
        _config.dtmf ? "on" : "off", _config.metadata ? "on" : "off");
    lock_guard<mutex> g(_statusMutex);
    _status = b;
}

string LineUsrp::status() const {
    lock_guard<mutex> g(_statusMutex);
    return _status;
}

    }
}
