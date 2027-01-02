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
#include <arpa/inet.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <cstring>

#include "kc1fsz-tools/Common.h"
#include "kc1fsz-tools/Clock.h"
#include "kc1fsz-tools/Log.h"

#include "EchoLinkDirectory.h"
#include "IAX2Util.h"
#include "LineEchoLink.h"
#include "Message.h"
#include "MessageConsumer.h"
#include "NodeLists.h"
#include "RtcpPackets.h"

using namespace std;

namespace kc1fsz {
    namespace amp {

// EchoLink's version bits
static const unsigned ECHOLINK_VERSION = 3;
static const unsigned KEEPALIVE_MS = 10000;
// A gap longer than this starts a new talk spurt
static const unsigned SPURT_GAP_MS = 400;
// A transmission that stops part way into a packet is filled out after this
static const unsigned TX_FLUSH_MS = 60;

static string upper(const string& s) {
    string o;
    for (char c : s)
        o += (char)toupper((unsigned char)c);
    return o;
}

string LineEchoLink::nodeNumber(unsigned id) {
    char b[16];
    snprintf(b, sizeof(b), "3%06u", id % 1000000);
    return b;
}

bool LineEchoLink::echoLinkId(const string& node, unsigned& id) {
    if (node.size() != 7 || node[0] != '3' || node.find_first_not_of("0123456789") != string::npos)
        return false;
    id = (unsigned)strtoul(node.c_str() + 1, nullptr, 10);
    return id != 0;
}

LineEchoLink::LineEchoLink(Log& log, Clock& clock, unsigned busId, MessageConsumer& bus,
    unsigned destLineId, EchoLinkDirectory& dir, NodeLists* lists)
:   _log(log), _clock(clock), _busId(busId), _bus(bus), _destLineId(destLineId),
    _dir(dir), _lists(lists) {
    int16_t silence[160] = { 0 };
    _gsm.encode(silence, 160, _silentFrame, 33);
}

LineEchoLink::~LineEchoLink() {
    close();
}

static int openUdp(Log& log, const string& bindAddr, int port) {
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0)
        return -1;
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    sockaddr_in a {};
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    a.sin_addr.s_addr = bindAddr.empty() ? INADDR_ANY : inet_addr(bindAddr.c_str());
    if (bind(fd, (sockaddr*)&a, sizeof(a)) != 0) {
        log.error("EchoLink: can't use UDP port %d (%s)", port, strerror(errno));
        ::close(fd);
        return -1;
    }
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
    return fd;
}

int LineEchoLink::open(const Config& config) {
    close();
    _config = config;
    _config.call = upper(_config.call);
    if (_config.maxStations == 0)
        _config.maxStations = 1;
    _stations.assign(_config.maxStations, Station());
    _audioFd = openUdp(_log, _config.bindAddr, _config.audioPort);
    _ctrlFd = openUdp(_log, _config.bindAddr, _config.audioPort + 1);
    if (_audioFd < 0 || _ctrlFd < 0) {
        close();
        return -1;
    }
    _dir.setStationCount(0, _config.maxStations);
    _log.info("EchoLink: %s is node %s, UDP %d/%d, up to %u stations", _config.call.c_str(),
        _config.node.c_str(), _config.audioPort, _config.audioPort + 1, _config.maxStations);
    return 0;
}

void LineEchoLink::close() {
    for (auto& s : _stations)
        if (s.active)
            _end(s, "EchoLink is closing", true);
    if (_audioFd >= 0) ::close(_audioFd);
    if (_ctrlFd >= 0) ::close(_ctrlFd);
    _audioFd = _ctrlFd = -1;
}

int LineEchoLink::getPolls(pollfd* fds, unsigned cap) {
    if (cap < 2)
        return -1;
    int n = 0;
    if (_audioFd >= 0) { fds[n].fd = _audioFd; fds[n].events = POLLIN; n++; }
    if (_ctrlFd >= 0) { fds[n].fd = _ctrlFd; fds[n].events = POLLIN; n++; }
    return n;
}

bool LineEchoLink::run2() {
    _readCtrl();
    _readAudio();
    return false;
}

// ----- Stations ----------------------------------------------------------

LineEchoLink::Station* LineEchoLink::_byIp(const string& ip) {
    for (auto& s : _stations)
        if (s.active && s.ip == ip)
            return &s;
    return nullptr;
}

LineEchoLink::Station* LineEchoLink::_byCallId(unsigned callId) {
    for (auto& s : _stations)
        if (s.active && s.callId == callId)
            return &s;
    return nullptr;
}

LineEchoLink::Station* LineEchoLink::_free() {
    for (auto& s : _stations)
        if (!s.active)
            return &s;
    return nullptr;
}

unsigned LineEchoLink::_activeCount() const {
    unsigned n = 0;
    for (const auto& s : _stations)
        if (s.active && s.connected)
            n++;
    return n;
}

void LineEchoLink::_countChanged() {
    _dir.setStationCount(_activeCount(), _config.maxStations);
}

void LineEchoLink::_sendTo(int fd, int port, const in_addr& addr, const uint8_t* buf, unsigned len) {
    if (fd < 0)
        return;
    sockaddr_in a {};
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    a.sin_addr = addr;
    sendto(fd, buf, len, 0, (sockaddr*)&a, sizeof(a));
}

void LineEchoLink::_sendSdes(Station& s) {
    uint8_t buf[512];
    const unsigned n = rtcp::makeSdes(buf, sizeof(buf), ECHOLINK_VERSION, _config.call,
        _config.name, "08:30");
    _sendTo(_ctrlFd, _config.audioPort + 1, s.addr, buf, n);
    s.lastSdesMs = _clock.timeMs();
}

void LineEchoLink::_sendBye(const in_addr& addr) {
    uint8_t buf[64];
    const unsigned n = rtcp::makeBye(buf, sizeof(buf), ECHOLINK_VERSION);
    _sendTo(_ctrlFd, _config.audioPort + 1, addr, buf, n);
}

// The text a station shows when it connects: ours, then who is here
void LineEchoLink::_sendInfo(Station& s) {
    string t = "oNDATA\r";
    string info = _config.info.empty() ? ("Ampersand node " + _config.node) : _config.info;
    for (char& c : info)
        if (c == '\n') c = '\r';
    t += info + "\r\rStations connected:\r";
    for (const auto& o : _stations)
        if (o.active && o.connected)
            t += o.call + "\r";
    _sendTo(_audioFd, _config.audioPort, s.addr, (const uint8_t*)t.data(), (unsigned)t.size() + 1);
}

void LineEchoLink::_sendChat(Station& s, const string& from, const string& text) {
    const string t = "oNDATA" + from + ">" + text + "\r\n";
    _sendTo(_audioFd, _config.audioPort, s.addr, (const uint8_t*)t.data(), (unsigned)t.size() + 1);
}

// The station is up: the conference gets the call
void LineEchoLink::_start(Station& s) {
    s.connected = true;
    s.callStarted = true;
    s.callStartTime = _clock.time();
    PayloadCallStart p;
    strcpyLimited(p.localNumber, _config.node.c_str(), sizeof(p.localNumber));
    strcpyLimited(p.remoteNumber, s.node.c_str(), sizeof(p.remoteNumber));
    p.codec = CODECType::IAX2_CODEC_GSM_FULL;
    p.startMs = s.callStartTime;
    p.originated = s.outbound;
    p.sourceAddrValidated = true;
    strcpyLimited(p.peerIp, s.ip.c_str(), sizeof(p.peerIp));
    p.peerPort = (uint16_t)_config.audioPort;
    MessageWrapper msg(Message::Type::SIGNAL, Message::SignalType::CALL_START,
        sizeof(p), (const uint8_t*)&p, 0, _clock.time());
    msg.setSource(_busId, s.callId);
    msg.setDest(_destLineId, Message::UNKNOWN_CALL_ID);
    _bus.consume(msg);
    _log.info("EchoLink: %s (%s, %s) connected%s as %s", s.call.c_str(), s.name.c_str(),
        s.ip.c_str(), s.outbound ? " (we called)" : "", s.node.c_str());
    for (auto& o : _stations)
        if (o.active && o.connected)
            _sendInfo(o);
    _countChanged();
}

void LineEchoLink::_end(Station& s, const char* why, bool sayBye) {
    if (!s.active)
        return;
    if (sayBye)
        _sendBye(s.addr);
    if (s.callStarted) {
        PayloadCallEnd p;
        strcpyLimited(p.localNumber, _config.node.c_str(), sizeof(p.localNumber));
        strcpyLimited(p.remoteNumber, s.node.c_str(), sizeof(p.remoteNumber));
        MessageWrapper msg(Message::Type::SIGNAL, Message::SignalType::CALL_END,
            sizeof(p), (const uint8_t*)&p, 0, _clock.time());
        msg.setSource(_busId, s.callId);
        msg.setDest(_destLineId, Message::UNKNOWN_CALL_ID);
        _bus.consume(msg);
    }
    _log.info("EchoLink: %s (%s) %s: %s", s.call.c_str(), s.node.c_str(),
        s.connected ? "disconnected" : "not connected", why);
    const bool wasConnected = s.connected;
    s = Station();
    if (wasConnected) {
        _countChanged();
        for (auto& o : _stations)
            if (o.active && o.connected)
                _sendInfo(o);
    }
}

void LineEchoLink::_callFailed(const string& target, const char* why) {
    _log.info("EchoLink: can't connect to %s: %s", target.c_str(), why);
    PayloadCallFailed p;
    strcpyLimited(p.targetNumber, target.c_str(), sizeof(p.targetNumber));
    strcpyLimited(p.message, why, sizeof(p.message));
    MessageWrapper msg(Message::Type::SIGNAL, Message::SignalType::CALL_FAILED,
        sizeof(p), (const uint8_t*)&p, 0, _clock.time());
    msg.setSource(_busId, Message::UNKNOWN_CALL_ID);
    msg.setDest(_destLineId, Message::UNKNOWN_CALL_ID);
    _bus.consume(msg);
}

// ----- Receiving -----------------------------------------------------------

void LineEchoLink::_readCtrl() {
    if (_ctrlFd < 0)
        return;
    uint8_t buf[1500];
    for (unsigned k = 0; k < 16; k++) {
        sockaddr_in from {};
        socklen_t fl = sizeof(from);
        const ssize_t n = recvfrom(_ctrlFd, buf, sizeof(buf), 0, (sockaddr*)&from, &fl);
        if (n <= 0)
            return;
        if (rtcp::isBye(buf, (unsigned)n))
            _onBye(from);
        else if (rtcp::isSdes(buf, (unsigned)n))
            _onSdes(buf, (unsigned)n, from);
    }
}

void LineEchoLink::_readAudio() {
    if (_audioFd < 0)
        return;
    uint8_t buf[1500];
    for (unsigned k = 0; k < 32; k++) {
        sockaddr_in from {};
        socklen_t fl = sizeof(from);
        const ssize_t n = recvfrom(_audioFd, buf, sizeof(buf) - 1, 0, (sockaddr*)&from, &fl);
        if (n <= 0)
            return;
        char ipb[INET_ADDRSTRLEN];
        inet_ntop(AF_INET, &from.sin_addr, ipb, sizeof(ipb));
        Station* s = _byIp(ipb);
        if (!s || !s->connected)
            continue;
        s->lastRxMs = _clock.timeMs();
        if (n >= 6 && memcmp(buf, "oNDATA", 6) == 0) {
            buf[n] = 0;
            _onText(*s, string((const char*)buf + 6, strnlen((const char*)buf + 6, n - 6)));
        } else
            _onAudio(*s, buf, (unsigned)n);
    }
}

void LineEchoLink::_onBye(const sockaddr_in& from) {
    char ipb[INET_ADDRSTRLEN];
    inet_ntop(AF_INET, &from.sin_addr, ipb, sizeof(ipb));
    Station* s = _byIp(ipb);
    if (s)
        _end(*s, "it said goodbye", false);
}

void LineEchoLink::_onSdes(const uint8_t* buf, unsigned len, const sockaddr_in& from) {
    char ipb[INET_ADDRSTRLEN];
    inet_ntop(AF_INET, &from.sin_addr, ipb, sizeof(ipb));
    const string ip = ipb;
    string name, call, rest;
    rtcp::sdesItem(buf, len, rtcp::SDES_NAME, name);
    rtcp::splitName(name, call, rest);
    const uint64_t now = _clock.timeMs();

    if (Station* s = _byIp(ip)) {
        s->lastRxMs = now;
        if (!s->connected) {
            // The station we called has answered
            if (!call.empty())
                s->call = call;
            s->name = rest;
            _start(*s);
        }
        return;
    }

    // A new station
    if (call.empty()) {
        _sendBye(from.sin_addr);
        return;
    }
    if (!_dir.loaded()) {
        _log.info("EchoLink: %s (%s) refused: the station list isn't here yet", call.c_str(), ipb);
        _sendBye(from.sin_addr);
        return;
    }
    EchoLinkDirectory::Station d;
    if (!_dir.check(call, ip, d)) {
        _log.info("EchoLink: %s (%s) refused: not in the EchoLink directory at that address",
            call.c_str(), ipb);
        _sendBye(from.sin_addr);
        return;
    }
    const string node = nodeNumber(d.id);
    {
        string why;
        if (!_admits(node, call, why) || (_admission && !_admission(node, why))) {
            _log.info("EchoLink: %s (%s) refused: %s", call.c_str(), node.c_str(), why.c_str());
            _sendBye(from.sin_addr);
            return;
        }
    }
    Station* s = _free();
    if (!s) {
        _log.info("EchoLink: %s (%s) refused: %u stations are connected already", call.c_str(),
            node.c_str(), _config.maxStations);
        // (it is told why, then goodbye)
        const string t = "oNDATA\rSorry, all " + to_string(_config.maxStations) +
            " connections are in use.\r";
        _sendTo(_audioFd, _config.audioPort, from.sin_addr, (const uint8_t*)t.data(),
            (unsigned)t.size() + 1);
        _sendBye(from.sin_addr);
        return;
    }
    *s = Station();
    s->active = true;
    s->callId = _nextCallId++;
    s->addr = from.sin_addr;
    s->ip = ip;
    s->call = call;
    s->name = rest;
    s->id = d.id;
    s->node = node;
    s->startMs = now;
    s->lastRxMs = now;
    _sendSdes(*s);
    _start(*s);
}

void LineEchoLink::_onAudio(Station& s, const uint8_t* buf, unsigned len) {
    if (len != rtcp::AUDIO_HEADER + rtcp::AUDIO_PAYLOAD || buf[1] != rtcp::PT_GSM ||
        rtcp::version(buf) != ECHOLINK_VERSION)
        return;
    const uint16_t seq = (uint16_t)((buf[2] << 8) | buf[3]);
    const uint64_t nowMs = _clock.timeMs();
    const uint32_t now = _clock.time();
    // Origin times: from the local clock at the start of a talk spurt, then
    // 80 ms a packet by the sequence number
    const int16_t ahead = (int16_t)(seq - s.spurtSeq);
    if (!s.spurt || nowMs - s.lastAudioRxMs > SPURT_GAP_MS || ahead < -50 || ahead > 200) {
        s.spurt = true;
        s.spurtSeq = seq;
        // (on the 20 ms grid)
        s.spurtOrigMs = ((now - s.callStartTime) / 20) * 20;
    }
    s.lastAudioRxMs = nowMs;
    const uint32_t orig = s.spurtOrigMs + (uint32_t)((int16_t)(seq - s.spurtSeq)) * 80;
    for (unsigned i = 0; i < rtcp::GSM_FRAMES; i++) {
        MessageWrapper msg(Message::Type::AUDIO, CODECType::IAX2_CODEC_GSM_FULL, rtcp::GSM_FRAME,
            buf + rtcp::AUDIO_HEADER + i * rtcp::GSM_FRAME, orig + i * 20, now);
        msg.setSource(_busId, s.callId);
        msg.setDest(_destLineId, Message::UNKNOWN_CALL_ID);
        _bus.consume(msg);
    }
}

void LineEchoLink::_onText(Station& s, const string& text) {
    // "\r..." is the station's info, "CALL>text" is chat
    if (text.empty() || text[0] == '\r')
        return;
    const size_t gt = text.find('>');
    if (gt == string::npos)
        return;
    string from = text.substr(0, gt);
    string msg = text.substr(gt + 1);
    while (!msg.empty() && (msg.back() == '\r' || msg.back() == '\n'))
        msg.pop_back();
    string clean;
    for (char c : msg)
        if (isprint((unsigned char)c))
            clean += c;
    _log.info("EchoLink chat from %s: %s", s.call.c_str(), clean.c_str());
    const string all = s.call + " 0 " + clean;
    MessageWrapper out(Message::Type::SIGNAL, Message::SignalType::CALL_MESSAGE, 
        all.size() + 1, (const uint8_t*)all.c_str(), 0, _clock.time());
    out.setSource(_busId, s.callId);
    out.setDest(_destLineId, Message::UNKNOWN_CALL_ID);
    _bus.consume(out);
    for (auto& o : _stations)
        if (o.active && o.connected && &o != &s)
            _sendChat(o, s.call, clean);
}

// ----- Connecting out ----------------------------------------------------------

void LineEchoLink::_connect(const string& target, const char* requestedBy) {
    EchoLinkDirectory::Station d;
    unsigned id = 0;
    bool found = false;
    if (echoLinkId(target, id))
        found = _dir.findById(id, d);
    else if (target.find_first_not_of("0123456789") == string::npos && !target.empty())
        found = _dir.findById((unsigned)strtoul(target.c_str(), nullptr, 10), d);
    else
        found = _dir.findByCall(target, d);
    if (!found) {
        _callFailed(target, _dir.loaded() ? "not in the EchoLink directory" :
            "no EchoLink station list yet");
        return;
    }
    const string node = nodeNumber(d.id);
    if (_byIp(d.ip)) {
        _callFailed(node, "already connected");
        return;
    }
    Station* s = _free();
    if (!s) {
        _callFailed(node, "no room for another station");
        return;
    }
    *s = Station();
    s->active = true;
    s->outbound = true;
    s->callId = _nextCallId++;
    if (inet_pton(AF_INET, d.ip.c_str(), &s->addr) != 1) {
        *s = Station();
        _callFailed(node, "bad address in the directory");
        return;
    }
    s->ip = d.ip;
    s->call = d.call;
    s->id = d.id;
    s->node = node;
    s->startMs = s->lastRxMs = _clock.timeMs();
    _log.info("EchoLink: connecting to %s (%s, %s)%s%s", d.call.c_str(), node.c_str(),
        d.ip.c_str(), requestedBy ? " for " : "", requestedBy ? requestedBy : "");
    _sendSdes(*s);
}

// ----- Sending ----------------------------------------------------------------

void LineEchoLink::_flushTx(Station& s) {
    if (s.txCount == 0)
        return;
    while (s.txCount < rtcp::GSM_FRAMES)
        memcpy(s.tx + rtcp::GSM_FRAME * s.txCount++, _silentFrame, rtcp::GSM_FRAME);
    uint8_t pkt[rtcp::AUDIO_HEADER + rtcp::AUDIO_PAYLOAD];
    const unsigned n = rtcp::makeAudio(pkt, sizeof(pkt), ECHOLINK_VERSION, s.txSeq++, s.tx);
    _sendTo(_audioFd, _config.audioPort, s.addr, pkt, n);
    s.txCount = 0;
}

void LineEchoLink::consume(const Message& msg) {
    if (msg.isSignal(Message::SignalType::CALL_NODE)) {
        PayloadCall p;
        if (msg.size() != sizeof(p))
            return;
        memcpy(&p, msg.body(), sizeof(p));
        p.targetNumber[sizeof(p.targetNumber) - 1] = 0;
        _connect(p.targetNumber, nullptr);
    } else if (msg.isSignal(Message::SignalType::DROP_CALL)) {
        if (Station* s = _byCallId(msg.getDestCallId()))
            _end(*s, "dropped", true);
    } else if (msg.isSignal(Message::SignalType::DROP_ALL_CALLS)) {
        for (auto& s : _stations)
            _end(s, "dropped", true);
    } else if (msg.isSignal(Message::SignalType::DROP_ALL_CALLS_OUTBOUND)) {
        for (auto& s : _stations)
            if (s.outbound)
                _end(s, "dropped", true);
    } else if (msg.getType() == Message::Type::AUDIO) {
        Station* s = _byCallId(msg.getDestCallId());
        if (!s || !s->connected || msg.getFormat() != CODECType::IAX2_CODEC_GSM_FULL ||
            msg.size() != rtcp::GSM_FRAME)
            return;
        memcpy(s->tx + rtcp::GSM_FRAME * s->txCount++, msg.body(), rtcp::GSM_FRAME);
        s->lastTxFrameMs = _clock.timeMs();
        if (s->txCount == rtcp::GSM_FRAMES)
            _flushTx(*s);
    }
}

void LineEchoLink::audioRateTick(uint32_t) {
    const uint64_t now = _clock.timeMs();
    for (auto& s : _stations)
        if (s.active && s.txCount && now - s.lastTxFrameMs > TX_FLUSH_MS)
            _flushTx(s);
    // Commands from other threads
    for (;;) {
        Cmd c;
        {
            lock_guard<mutex> g(_cmdMutex);
            if (_cmds.empty())
                break;
            c = std::move(_cmds.front());
            _cmds.pop_front();
        }
        c.result.set_value(_doCommand(c.args, c.canChange));
    }
}

// Either its node number or its call sign may be on the lists
bool LineEchoLink::_admits(const string& node, const string& call, string& why) const {
    if (!_lists)
        return true;
    if (_lists->has("denylist", node) || _lists->has("denylist", call)) {
        why = "on the denylist";
        return false;
    }
    if (_lists->getNodePolicy() == NodeLists::Policy::ALLOWLIST &&
        !_lists->has("allowlist", node) && !_lists->has("allowlist", call)) {
        why = "not on the allowlist";
        return false;
    }
    return true;
}

void LineEchoLink::oneSecTick() {
    const uint64_t now = _clock.timeMs();
    for (auto& s : _stations) {
        if (!s.active)
            continue;
        // A station that the lists don't let in any more goes (not one we called)
        if (s.connected && !s.outbound) {
            string why;
            if (!_admits(s.node, s.call, why)) {
                _end(s, ("the lists don't let it in any more: " + why).c_str(), true);
                continue;
            }
        }
        if (!s.connected) {
            if (now - s.startMs > _config.connectTimeoutSec * 1000ull) {
                const string node = s.node;
                _end(s, "no answer", true);
                _callFailed(node, "no answer");
            } else if (now - s.lastSdesMs >= 5000)
                _sendSdes(s);
            continue;
        }
        if (now - s.lastRxMs > _config.rxTimeoutSec * 1000ull) {
            _end(s, "not heard from", true);
            continue;
        }
        if (now - s.lastSdesMs >= KEEPALIVE_MS)
            _sendSdes(s);
    }
}

// ----- Commands -------------------------------------------------------------

string LineEchoLink::command(const vector<string>& args, bool canChange) {
    future<string> f;
    {
        lock_guard<mutex> g(_cmdMutex);
        _cmds.push_back(Cmd { args, canChange, promise<string>() });
        f = _cmds.back().result.get_future();
    }
    if (f.wait_for(chrono::seconds(2)) != future_status::ready)
        return "EchoLink didn't answer\n";
    return f.get();
}

string LineEchoLink::_doCommand(const vector<string>& a, bool canChange) {
    const string what = a.empty() ? "status" : a[0];
    if (what == "status" || what == "stations") {
        string o = "EchoLink " + _config.call + ", node " + _config.node + ": " + _dir.status() +
            "; " + to_string(_dir.size()) + " stations in the directory\n";
        o += to_string(_activeCount()) + " of " + to_string(_config.maxStations) + " connected\n";
        for (const auto& s : _stations)
            if (s.active)
                o += s.node + " " + s.call + " " + s.ip + (s.connected ? "" : " (connecting)") +
                    (s.outbound ? " (we called)" : "") + "\n";
        return o;
    }
    if (what == "find" && a.size() >= 2) {
        EchoLinkDirectory::Station d;
        unsigned id = 0;
        const bool f = echoLinkId(a[1], id) ? _dir.findById(id, d) :
            a[1].find_first_not_of("0123456789") == string::npos ?
                _dir.findById((unsigned)strtoul(a[1].c_str(), nullptr, 10), d) : _dir.findByCall(a[1], d);
        if (!f)
            return a[1] + " isn't in the directory\n";
        return nodeNumber(d.id) + " " + d.call + " " + d.ip + " " + d.desc + "\n";
    }
    if (!canChange)
        return "Not allowed\n";
    if (what == "connect" && a.size() >= 2) {
        _connect(a[1], "a command");
        return "Connecting to " + a[1] + "\n";
    }
    if (what == "drop" && a.size() >= 2) {
        for (auto& s : _stations)
            if (s.active && (s.node == a[1] || s.call == upper(a[1]))) {
                _end(s, "dropped by a command", true);
                return "Dropped " + a[1] + "\n";
            }
        return a[1] + " isn't connected\n";
    }
    if (what == "chat" && a.size() >= 2) {
        string text;
        for (size_t i = 1; i < a.size(); i++)
            text += (i > 1 ? " " : "") + a[i];
        unsigned n = 0;
        for (auto& s : _stations)
            if (s.active && s.connected) {
                _sendChat(s, _config.call, text);
                n++;
            }
        _log.info("EchoLink chat from %s: %s", _config.call.c_str(), text.c_str());
        return "Sent to " + to_string(n) + " stations\n";
    }
    return "echolink status | find <number|call> | connect <number|call> | drop <number|call> | chat <text>\n";
}

    }
}
