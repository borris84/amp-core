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

#include <cstdint>

#include "Transcoder.h"

struct gsm_state;

namespace kc1fsz {

/**
 * GSM 06.10 full rate (what EchoLink uses): 160 samples at
 * 8 kHz (20 ms) <-> 33 bytes. Uses libgsm. Keeps state, so one per stream.
 */
class Transcoder_GSM : public Transcoder {
public:
    static const unsigned FRAME_SIZE = 33;

    Transcoder_GSM();
    ~Transcoder_GSM();
    Transcoder_GSM(const Transcoder_GSM&) = delete;
    Transcoder_GSM& operator=(const Transcoder_GSM&) = delete;

    virtual void reset();
    virtual bool decode(const uint8_t* source, unsigned sourceLen,
        int16_t* dest, unsigned destLen);
    virtual bool encode(const int16_t* source, unsigned sourceLen,
        uint8_t* dest, unsigned destLen);

private:
    struct gsm_state* _dec = nullptr;
    struct gsm_state* _enc = nullptr;
};

}
