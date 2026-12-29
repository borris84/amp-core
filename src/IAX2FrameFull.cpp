/**
 * Copyright (C) 2025, Bruce MacKinnon KC1FSZ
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
#include <cassert>
#include <iostream>
#include <algorithm>

#include "kc1fsz-tools/Common.h"
#include "kc1fsz-tools/NetUtils.h"
#include "kc1fsz-tools/fixedstring.h"

#include "IAX2Util.h"
#include "IAX2FrameFull.h"

using namespace std;

namespace kc1fsz {

const unsigned IAX2FrameFull::MAX_BUF_LEN;

IAX2FrameFull::IAX2FrameFull() {
}

IAX2FrameFull::IAX2FrameFull(const uint8_t* buf, unsigned bufLen) {
    // Be careful here, don't take more than we can hold
    unsigned acceptableLen = std::min(bufLen, MAX_BUF_LEN);
    std::memcpy(_buf, buf, acceptableLen);
    _bufLen = acceptableLen;
}

IAX2FrameFull::IAX2FrameFull(const IAX2FrameFull& other) {
    std::memcpy(_buf, other._buf, other._bufLen);
    _bufLen = other._bufLen;
}

uint16_t IAX2FrameFull::getSourceCallId() const {
    // Mask off the frame type flag
    return unpack_uint16_be(_buf + 0) & 0x7fff;
}

uint16_t IAX2FrameFull::getDestCallId() const {
    // Mask off the retransmission flag
    return unpack_uint16_be(_buf + 2) & 0x7fff;
}

bool IAX2FrameFull::isNoACKRequired() const {
    return isTypeClass(IAX2_TYPE_IAX, IAX2_SUBCLASS_IAX_ACK) ||
        isTypeClass(IAX2_TYPE_IAX, IAX2_SUBCLASS_IAX_VNAK) ||
        isTypeClass(IAX2_TYPE_IAX, IAX2_SUBCLASS_IAX_PING) ||
        isTypeClass(IAX2_TYPE_IAX, IAX2_SUBCLASS_IAX_LAGRQ);
}

/**
    When the following messages are received, an ACK MUST be sent in
    return: NEW, HANGUP, REJECT, ACCEPT, PONG, AUTHREP, REGREL, REGACK,
    REGREJ, TXREL.  

    Everything that isn't an IAX control message (text, key/unkey, answer, 
    DTMF, full voice frames, ...) has no reply that would confirm it, so it
    gets an ACK too, as Asterisk does. Without one, the peer only hears that
    it arrived when we happen to send something else. A SharkRF M1KE sends its
    link list ("L ...") again every 500 ms and, after 5 s, calls again.
*/
bool IAX2FrameFull::isACKRequired() const {
    if (getType() != FrameType::IAX2_TYPE_IAX)
        return true;
    return 
        // NEW
        getSubclass() == 1 ||
        // PONG
        getSubclass() == 3 ||
        // HANGUP
        getSubclass() == 5 ||
        // REJECT
        getSubclass() == 6 ||
        // ACCEPT
        getSubclass() == 7 ||
        // AUTHREP
        getSubclass() == 9 ||
        // LAGRP
        getSubclass() == 12;
}

// See RFC Section 7
// https://datatracker.ietf.org/doc/html/rfc5456#section-7
bool IAX2FrameFull::shouldIncrementSequence() const {
    if (isACK() || 
        isTypeClass(FrameType::IAX2_TYPE_IAX, IAXSubclass::IAX2_SUBCLASS_IAX_INVAL) ||
        isTypeClass(FrameType::IAX2_TYPE_IAX, IAXSubclass::IAX2_SUBCLASS_IAX_VNAK))
        return false;
    else
        return true;
}

void IAX2FrameFull::setHeader(uint16_t sourceCallId, uint16_t destCallId,
    uint32_t callMs, uint8_t oSeqNo, uint8_t iSeqNo,
    uint8_t type, uint8_t subclass) {
    _buf[0] = 0b10000000 | ((sourceCallId >> 8) & 0b01111111);
    _buf[1] = sourceCallId & 0xff;
    _buf[2] = 0b00000000 | ((destCallId >> 8) & 0b01111111);
    _buf[3] = destCallId & 0xff;
    _buf[4] = (callMs >> 24) & 0xff;
    _buf[5] = (callMs >> 16) & 0xff;
    _buf[6] = (callMs >> 8) & 0xff;
    _buf[7] = (callMs >> 0) & 0xff;
    _buf[8] = oSeqNo;
    _buf[9] = iSeqNo;
    _buf[10] = type;
    _buf[11] = subclass;
}

void IAX2FrameFull::setBody(const uint8_t* body, unsigned bodyLen) {
    assert(bodyLen <= MAX_BODY_LEN);
    memcpy(_buf + 12, body, bodyLen);
    _bufLen = 12 + bodyLen;
}

unsigned IAX2FrameFull::_spaceLeft() const {
    return MAX_BUF_LEN - _bufLen;
}

void IAX2FrameFull::addIE_uint32(uint8_t id, uint32_t value) {
    assert(_spaceLeft() >= 6); 
    _buf[_bufLen] = id;
    _buf[_bufLen + 1] = 4;
    pack_uint32_be(value, _buf + _bufLen + 2);
    _bufLen += 6;
}

void IAX2FrameFull::addIE_uint16(uint8_t id, uint16_t value) {
    assert(_spaceLeft() >= 4); 
    _buf[_bufLen] = id;
    _buf[_bufLen + 1] = 2;
    pack_uint16_be(value, _buf + _bufLen + 2);
    _bufLen += 4;
}

void IAX2FrameFull::addIE_uint8(uint8_t id, uint8_t value) {
    assert(_spaceLeft() >= 3); 
    _buf[_bufLen] = id;
    _buf[_bufLen + 1] = 1;
    _buf[_bufLen + 2] = value;
    _bufLen += 3;
}

void IAX2FrameFull::addIE_str(uint8_t id, const char* value, unsigned valueLen) {
    assert(_spaceLeft() >= 2 + valueLen && valueLen < 255); 
    _buf[_bufLen] = id;
    _buf[_bufLen + 1] = valueLen;
    for (unsigned i = 0; i < valueLen; i++)
        _buf[_bufLen + 2 + i] = value[i];
    _bufLen += (2 + valueLen);
}

void IAX2FrameFull::addIE_str(uint8_t id, const char* value) {
    addIE_str(id, value, strlen(value));
}

void IAX2FrameFull::addIE_str(uint8_t id, const fixedstring& value) {
    addIE_str(id, value.c_str(), value.size());
}

void IAX2FrameFull::addIE_raw(uint8_t id, const uint8_t* value, unsigned valueLen) {
    assert(_spaceLeft() >= 2 + valueLen && valueLen < 255); 
    _buf[_bufLen] = id;
    _buf[_bufLen + 1] = valueLen;
    for (unsigned i = 0; i < valueLen; i++)
        _buf[_bufLen + 2 + i] = value[i];
    _bufLen += (2 + valueLen);
}

bool IAX2FrameFull::getIE_uint16(uint8_t id, uint16_t* result) const {
    if (extractIE_uint16(_buf + 12, _bufLen - 12, id, result) == 0)
        return true;
    else 
        return false;
}

bool IAX2FrameFull::getIE_uint32(uint8_t id, uint32_t* result) const {
    if (extractIE_uint32(_buf + 12, _bufLen - 12, id, result) == 0)
        return true;
    else 
        return false;
}

bool IAX2FrameFull::getIE_str(uint8_t id, char* buf, unsigned bufMaxLen) const {
    // Leave space for the null that will be added
    int rc = extractIE_raw(_buf + 12, _bufLen - 12, id, (uint8_t*)buf, bufMaxLen - 1);
    if (rc > 0) {
        // Apply the null-termination
        buf[rc] = 0;
        return true;
    }
    else {
        return false;
    }
}

int IAX2FrameFull::getIE_raw(uint8_t id, uint8_t* buf, unsigned bufCapacity) const {
    int rc = extractIE_raw(_buf + 12, _bufLen - 12, id, buf, bufCapacity);
    if (rc == -1)
        return -1;
    else 
        return rc;
}

}
