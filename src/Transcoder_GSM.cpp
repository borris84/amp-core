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
#include <gsm.h>

#include "Transcoder_GSM.h"

namespace kc1fsz {

Transcoder_GSM::Transcoder_GSM() {
    _dec = gsm_create();
    _enc = gsm_create();
}

Transcoder_GSM::~Transcoder_GSM() {
    if (_dec) gsm_destroy(_dec);
    if (_enc) gsm_destroy(_enc);
}

void Transcoder_GSM::reset() {
    if (_dec) gsm_destroy(_dec);
    if (_enc) gsm_destroy(_enc);
    _dec = gsm_create();
    _enc = gsm_create();
}

bool Transcoder_GSM::decode(const uint8_t* source, unsigned sourceLen,
    int16_t* dest, unsigned destLen) {
    if (!_dec || sourceLen != FRAME_SIZE || destLen < 160)
        return false;
    return gsm_decode(_dec, const_cast<gsm_byte*>(source), dest) == 0;
}

bool Transcoder_GSM::encode(const int16_t* source, unsigned sourceLen,
    uint8_t* dest, unsigned destLen) {
    if (!_enc || sourceLen < 160 || destLen < FRAME_SIZE)
        return false;
    gsm_encode(_enc, const_cast<gsm_signal*>(source), dest);
    return true;
}

}
