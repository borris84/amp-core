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
#include <cstdio>
#include <cstring>

#include "RtcpPackets.h"

using namespace std;

namespace kc1fsz {
    namespace amp {
        namespace rtcp {

// The empty receiver report that comes first
static unsigned putRR(uint8_t* p, unsigned version) {
    p[0] = (uint8_t)(version << 6);
    p[1] = RR;
    p[2] = 0;
    p[3] = 1;
    memset(p + 4, 0, 4);
    return 8;
}

static bool addText(uint8_t*& ap, const uint8_t* end, uint8_t type, const string& s) {
    const size_t n = s.size() > 255 ? 255 : s.size();
    if (ap + 2 + n > end)
        return false;
    *ap++ = type;
    *ap++ = (uint8_t)n;
    memcpy(ap, s.data(), n);
    ap += n;
    return true;
}

unsigned makeSdes(uint8_t* buf, unsigned cap, unsigned version, const string& call,
    const string& name, const string& phone, const string& priv) {
    if (cap < 64)
        return 0;
    const uint8_t* end = buf + cap;
    uint8_t* p = buf + putRR(buf, version);
    // SDES, one source (0)
    p[0] = (uint8_t)((version << 6) | 1);
    p[1] = SDES;
    memset(p + 4, 0, 4);
    uint8_t* ap = p + 8;
    char nm[300];
    snprintf(nm, sizeof(nm), "%-15s%s", call.c_str(), name.c_str());
    if (!addText(ap, end, SDES_CNAME, "CALLSIGN") ||
        !addText(ap, end, SDES_NAME, nm) ||
        !addText(ap, end, SDES_EMAIL, "CALLSIGN") ||
        !addText(ap, end, SDES_PHONE, phone) ||
        (!priv.empty() && !addText(ap, end, SDES_PRIV, priv)))
        return 0;
    if (ap + 2 > end)
        return 0;
    *ap++ = SDES_END;
    *ap++ = 0;
    while ((ap - p) & 3) {
        if (ap >= end)
            return 0;
        *ap++ = 0;
    }
    const unsigned words = (unsigned)((ap - p) / 4) - 1;
    p[2] = (uint8_t)(words >> 8);
    p[3] = (uint8_t)words;
    return (unsigned)(ap - buf);
}

unsigned makeBye(uint8_t* buf, unsigned cap, unsigned version) {
    if (cap < 32)
        return 0;
    uint8_t* p = buf + putRR(buf, version);
    p[0] = (uint8_t)((version << 6) | 1);
    p[1] = BYE;
    memset(p + 4, 0, 4);
    uint8_t* ap = p + 8;
    // (the reason, as EchoLink's own software gives it)
    const char* why = "jan2002";
    *ap++ = (uint8_t)strlen(why);
    memcpy(ap, why, strlen(why));
    ap += strlen(why);
    while ((ap - p) & 3)
        *ap++ = 0;
    const unsigned words = (unsigned)((ap - p) / 4) - 1;
    p[2] = (uint8_t)(words >> 8);
    p[3] = (uint8_t)words;
    return (unsigned)(ap - buf);
}

unsigned makeAudio(uint8_t* buf, unsigned cap, unsigned version, uint16_t seq,
    const uint8_t* gsm4) {
    if (cap < AUDIO_HEADER + AUDIO_PAYLOAD)
        return 0;
    buf[0] = (uint8_t)(version << 6);
    buf[1] = PT_GSM;
    buf[2] = (uint8_t)(seq >> 8);
    buf[3] = (uint8_t)seq;
    memset(buf + 4, 0, 8);
    memcpy(buf + AUDIO_HEADER, gsm4, AUDIO_PAYLOAD);
    return AUDIO_HEADER + AUDIO_PAYLOAD;
}

// Walks the parts of a compound RTCP packet; false if it isn't one
template<typename F>
static bool walk(const uint8_t* p, unsigned len, F f) {
    const uint8_t* end = p + len;
    if (len < 8)
        return false;
    const unsigned v = p[0] >> 6;
    if (v < 1 || (p[0] & 0x20) || (p[1] != RR && p[1] != 200))
        return false;
    while (p + 4 <= end && (unsigned)(p[0] >> 6) == v) {
        const unsigned n = ((p[2] << 8) | p[3]) * 4 + 4;
        if (p + n > end)
            return false;
        if (f(p, n))
            return true;
        p += n;
    }
    return false;
}

bool isSdes(const uint8_t* p, unsigned len) {
    return walk(p, len, [](const uint8_t* q, unsigned) { return q[1] == SDES; });
}

bool isBye(const uint8_t* p, unsigned len) {
    return walk(p, len, [](const uint8_t* q, unsigned) { return q[1] == BYE; });
}

bool sdesItem(const uint8_t* p, unsigned len, uint8_t item, string& out) {
    bool found = false;
    walk(p, len, [&](const uint8_t* q, unsigned n) {
        if (q[1] != SDES || (q[0] & 0x1f) == 0)
            return false;
        const uint8_t* cp = q + 8;
        const uint8_t* lp = q + n;
        while (cp + 2 <= lp && cp[0] != SDES_END) {
            const uint8_t t = cp[0], l = cp[1];
            if (cp + 2 + l > lp)
                break;
            if (t == item) {
                out.assign((const char*)cp + 2, l);
                found = true;
                break;
            }
            cp += 2 + l;
        }
        return true;
    });
    return found;
}

void splitName(const string& name, string& call, string& rest) {
    call.clear();
    rest.clear();
    size_t i = 0;
    while (i < name.size() && isspace((unsigned char)name[i])) i++;
    while (i < name.size() && !isspace((unsigned char)name[i])) {
        const char c = name[i++];
        if (isalnum((unsigned char)c) || c == '-' || c == '/' || c == '*' || c == '_')
            if (call.size() < 32)
                call += (char)toupper((unsigned char)c);
    }
    while (i < name.size() && isspace((unsigned char)name[i])) i++;
    for (; i < name.size(); i++)
        if (isprint((unsigned char)name[i]))
            rest += name[i];
    while (!rest.empty() && rest.back() == ' ')
        rest.pop_back();
}

        }
    }
}
