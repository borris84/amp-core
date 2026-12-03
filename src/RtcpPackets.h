/**
 * Copyright (C) 2026, Ampersand project contributors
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

#include <cstdint>
#include <string>

namespace kc1fsz {
    namespace amp {

/**
 * The RTP/RTCP packets EchoLink and thebridge/thelinkbox use (after Speak
 * Freely): RTCP with an empty receiver report first, then an SDES or a BYE,
 * and audio as 4 GSM frames (80 ms) after a 12-byte RTP header. EchoLink
 * puts 3 in the version bits; thebridge's RTP port takes the standard 2.
 */
namespace rtcp {

const uint8_t RR = 201;
const uint8_t SDES = 202;
const uint8_t BYE = 203;

const uint8_t SDES_END = 0;
const uint8_t SDES_CNAME = 1;
const uint8_t SDES_NAME = 2;
const uint8_t SDES_EMAIL = 3;
const uint8_t SDES_PHONE = 4;
const uint8_t SDES_PRIV = 8;

const unsigned GSM_FRAMES = 4;
const unsigned GSM_FRAME = 33;
const unsigned AUDIO_HEADER = 12;
const unsigned AUDIO_PAYLOAD = GSM_FRAMES * GSM_FRAME;
const uint8_t PT_GSM = 3;

/**
 * An SDES: CNAME "CALLSIGN", NAME is the call sign padded to 15 then the
 * name, EMAIL "CALLSIGN", PHONE (EchoLink: "08:30"; thebridge's RTP port:
 * the password), and PRIV if it isn't empty.
 * @returns The size, or 0 if it doesn't fit.
 */
unsigned makeSdes(uint8_t* buf, unsigned cap, unsigned version, const std::string& call,
    const std::string& name, const std::string& phone, const std::string& priv = "");
unsigned makeBye(uint8_t* buf, unsigned cap, unsigned version);
unsigned makeAudio(uint8_t* buf, unsigned cap, unsigned version, uint16_t seq,
    const uint8_t* gsm4);

/** RTCP (an SR or RR first) that has an SDES / a BYE in it. */
bool isSdes(const uint8_t* p, unsigned len);
bool isBye(const uint8_t* p, unsigned len);
/** An item of the SDES in an RTCP packet. */
bool sdesItem(const uint8_t* p, unsigned len, uint8_t item, std::string& out);
/** Splits an SDES NAME into a call sign (A-Z, 0-9, -, /, *, _) and a name. */
void splitName(const std::string& name, std::string& call, std::string& rest);

/** The version bits of an RTP/RTCP packet. */
inline unsigned version(const uint8_t* p) { return p[0] >> 6; }

}
    }
}
