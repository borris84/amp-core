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
#include <lame/lame.h>

#include <cstring>
#include <algorithm>

#include "amp/Ampersand.h"
#include "Mp3Encoder.h"

using namespace std;

namespace kc1fsz {
    namespace amp {

Mp3Encoder::Mp3Encoder() {
}

Mp3Encoder::~Mp3Encoder() {
    _close();
}

void Mp3Encoder::_close() {
    if (_lame) {
        lame_close(_lame);
        _lame = nullptr;
    }
}

bool Mp3Encoder::init(unsigned sampleRate, unsigned channels, unsigned bitrateKbps,
    std::string& err) {
    if (sampleRate != 48000 && sampleRate != 16000 && sampleRate != 8000) {
        err = "sample rate must be 48000, 16000 or 8000";
        return false;
    }
    if (channels != 1 && channels != 2) {
        err = "channels must be 1 or 2";
        return false;
    }
    if (bitrateKbps < 8 || bitrateKbps > 320) {
        err = "bitrate must be 8 to 320 kbps";
        return false;
    }
    _sampleRate = sampleRate;
    _channels = channels;
    _kbps = bitrateKbps;
    for (unsigned c = 0; c < 2; c++)
        _resamplers[c].setRates(48000, sampleRate);
    if (!restart()) {
        err = "LAME could not be set up with these settings";
        return false;
    }
    return true;
}

bool Mp3Encoder::restart() {
    _close();
    for (unsigned c = 0; c < 2; c++)
        _resamplers[c].reset();
    _lame = lame_init();
    if (!_lame)
        return false;
    lame_set_in_samplerate(_lame, _sampleRate);
    lame_set_out_samplerate(_lame, _sampleRate);
    lame_set_num_channels(_lame, _channels);
    lame_set_mode(_lame, _channels == 1 ? MONO : JOINT_STEREO);
    lame_set_VBR(_lame, vbr_off);
    lame_set_brate(_lame, _kbps);
    lame_set_quality(_lame, 2);
    // No Xing/Info header: this is a live stream
    lame_set_bWriteVbrTag(_lame, 0);
    if (lame_init_params(_lame) < 0) {
        _close();
        return false;
    }
    _actualKbps = lame_get_brate(_lame);
    return true;
}

void Mp3Encoder::encode(const int16_t* pcm48k, std::vector<uint8_t>& out) {

    if (!_lame)
        return;

    const unsigned inBlock = BLOCK_SIZE_48K;
    const unsigned outBlock = _sampleRate / 50;
    int16_t chan[2][BLOCK_SIZE_48K];

    for (unsigned c = 0; c < _channels; c++) {
        int16_t in[BLOCK_SIZE_48K];
        for (unsigned i = 0; i < inBlock; i++)
            in[i] = pcm48k[i * _channels + c];
        if (_sampleRate == 48000) {
            memcpy(chan[c], in, sizeof(in));
        } else {
            _resamplers[c].resample(in, inBlock, chan[c], outBlock);
            // The filter can overshoot a little 
            for (unsigned i = 0; i < outBlock; i++)
                chan[c][i] = std::max((int16_t)-CEILING, std::min(CEILING, chan[c][i]));
        }
    }

    // The worst case from the LAME docs
    const size_t cap = (size_t)(1.25 * outBlock + 7200);
    const size_t base = out.size();
    out.resize(base + cap);
    int n;
    if (_channels == 1)
        n = lame_encode_buffer(_lame, chan[0], chan[0], outBlock, out.data() + base, cap);
    else 
        n = lame_encode_buffer(_lame, chan[0], chan[1], outBlock, out.data() + base, cap);
    out.resize(base + (n > 0 ? n : 0));
}

    }
}
