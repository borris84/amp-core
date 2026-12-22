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
#include <cstring>

#include "kc1fsz-tools/Common.h"
#include "kc1fsz-tools/Clock.h"
#include "kc1fsz-tools/Log.h"

#include "IAX2Util.h"
#include "LineLocalLink.h"
#include "Message.h"
#include "MessageConsumer.h"

using namespace std;

namespace kc1fsz {
    namespace amp {

static const unsigned CALL_A = 1;
static const unsigned CALL_B = 2;
static const unsigned RELINK_MS = 3000;

LineLocalLink::LineLocalLink(Log& log, Clock& clock, unsigned busId, MessageConsumer& bus,
    unsigned lineA, const string& nodeA, unsigned lineB, const string& nodeB)
:   _log(log), _clock(clock), _busId(busId), _bus(bus), _lineA(lineA), _lineB(lineB),
    _nodeA(nodeA), _nodeB(nodeB) {
}

void LineLocalLink::start() {
    _started = true;
    _startTime = _clock.time();
    _startCall(CALL_A);
    _startCall(CALL_B);
    _up = true;
    _log.info("Local link %s - %s up", _nodeA.c_str(), _nodeB.c_str());
}

void LineLocalLink::_startCall(unsigned callId) {
    const bool a = callId == CALL_A;
    PayloadCallStart p;
    strcpyLimited(p.localNumber, (a ? _nodeA : _nodeB).c_str(), sizeof(p.localNumber));
    strcpyLimited(p.remoteNumber, (a ? _nodeB : _nodeA).c_str(), sizeof(p.remoteNumber));
    p.codec = CODECType::IAX2_CODEC_SLIN_48K;
    // (no network: nothing to smooth out)
    p.bypassJitterBuffer = true;
    p.startMs = _startTime;
    p.originated = a;
    p.sourceAddrValidated = true;
    strcpyLimited(p.peerIp, "local", sizeof(p.peerIp));
    MessageWrapper msg(Message::Type::SIGNAL, Message::SignalType::CALL_START,
        sizeof(p), (const uint8_t*)&p, 0, _clock.time());
    msg.setSource(_busId, callId);
    msg.setDest(a ? _lineA : _lineB, Message::UNKNOWN_CALL_ID);
    _bus.consume(msg);
}

void LineLocalLink::_endCalls(const char* why) {
    for (unsigned callId : { CALL_A, CALL_B }) {
        const bool a = callId == CALL_A;
        PayloadCallEnd p;
        strcpyLimited(p.localNumber, (a ? _nodeA : _nodeB).c_str(), sizeof(p.localNumber));
        strcpyLimited(p.remoteNumber, (a ? _nodeB : _nodeA).c_str(), sizeof(p.remoteNumber));
        MessageWrapper msg(Message::Type::SIGNAL, Message::SignalType::CALL_END,
            sizeof(p), (const uint8_t*)&p, 0, _clock.time());
        msg.setSource(_busId, callId);
        msg.setDest(a ? _lineA : _lineB, Message::UNKNOWN_CALL_ID);
        _bus.consume(msg);
    }
    _up = false;
    _downAtMs = _clock.timeMs();
    _log.info("Local link %s - %s down (%s), up again in %u s", _nodeA.c_str(), _nodeB.c_str(),
        why, RELINK_MS / 1000);
}

void LineLocalLink::consume(const Message& msg) {
    const unsigned callId = msg.getDestCallId();
    if (callId != CALL_A && callId != CALL_B)
        return;
    if (msg.isSignal(Message::SignalType::DROP_CALL)) {
        if (_up)
            _endCalls("dropped");
        return;
    }
    if (!_up)
        return;
    // What one Bridge sends to its call, the other gets from its own
    const bool fromA = callId == CALL_A;
    const unsigned otherLine = fromA ? _lineB : _lineA;
    const unsigned otherCall = fromA ? CALL_B : CALL_A;
    if (msg.getType() == Message::Type::AUDIO &&
        msg.getFormat() == CODECType::IAX2_CODEC_SLIN_48K) {
        MessageWrapper out(Message::Type::AUDIO, CODECType::IAX2_CODEC_SLIN_48K, msg.size(),
            msg.body(), _clock.time() - _startTime, _clock.time());
        out.setSource(_busId, otherCall);
        out.setDest(otherLine, Message::UNKNOWN_CALL_ID);
        _bus.consume(out);
    } else if (msg.isSignal(Message::SignalType::RADIO_UNKEY_GEN)) {
        MessageEmpty out(Message::Type::SIGNAL, Message::SignalType::RADIO_UNKEY, 0, _clock.time());
        out.setSource(_busId, otherCall);
        out.setDest(otherLine, Message::UNKNOWN_CALL_ID);
        _bus.consume(out);
    }
}

void LineLocalLink::oneSecTick() {
    if (_started && !_up && _clock.timeMs() - _downAtMs >= RELINK_MS) {
        _startCall(CALL_A);
        _startCall(CALL_B);
        _up = true;
        _log.info("Local link %s - %s up again", _nodeA.c_str(), _nodeB.c_str());
    }
}

    }
}
