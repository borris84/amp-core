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
#include <cmath>
#include <algorithm>

#include "StreamMixer.h"

using namespace std;

namespace kc1fsz {
    namespace amp {

StreamMixer::StreamMixer() 
:   _monoLimiter(1),
    _stereoLimiter(2) {
}

void StreamMixer::panGains(unsigned slot, float& left, float& right) {
    // Position from -1 (left) to +1 (right)
    float pos = 0;
    if (slot > 0) {
        const unsigned n = slot - 1;
        const float amount = 1.0f / (float)(n / 2 + 1);
        pos = (n % 2 == 0) ? -amount : amount;
    }
    const float theta = (pos + 1.0f) * (float)M_PI / 4.0f;
    left = std::cos(theta);
    right = std::sin(theta);
}

unsigned StreamMixer::_slotFor(unsigned id) {
    for (unsigned i = 0; i < _slotOwner.size(); i++)
        if (_slotOwner[i] == id)
            return i;
    for (unsigned i = 0; i < _slotOwner.size(); i++) {
        if (_slotOwner[i] == NO_OWNER) {
            _slotOwner[i] = id;
            return i;
        }
    }
    _slotOwner.push_back(id);
    return _slotOwner.size() - 1;
}

float StreamMixer::takeMinLimiterGain() {
    float g = std::min(_minGain, std::min(_monoLimiter.takeMinGain(), 
        _stereoLimiter.takeMinGain()));
    _minGain = 1.0f;
    return g;
}

void StreamMixer::tapAudio(const BridgeTapSource* sources, unsigned count) {

    if (_monoSinks.empty() && _stereoSinks.empty())
        return;

    // Release the positions of any calls that have gone, and give new
    // calls a position.
    for (unsigned i = 0; i < _slotOwner.size(); i++) {
        if (_slotOwner[i] == NO_OWNER)
            continue;
        bool found = false;
        for (unsigned j = 0; j < count; j++) {
            if (sources[j].id == _slotOwner[i]) {
                found = true;
                break;
            }
        }
        if (!found)
            _slotOwner[i] = NO_OWNER;
    }
    // Calls that connected on this tick are placed in the order they appear
    unsigned slots[64];
    const unsigned n = std::min(count, 64u);
    for (unsigned j = 0; j < n; j++)
        slots[j] = _slotFor(sources[j].id);

    float mono[BLOCK] = { 0 };
    float left[BLOCK] = { 0 };
    float right[BLOCK] = { 0 };
    const bool wantStereo = !_stereoSinks.empty();
    const bool wantMono = !_monoSinks.empty();

    for (unsigned j = 0; j < n; j++) {
        if (sources[j].a == nullptr && sources[j].b == nullptr)
            continue;
        float gl = 0, gr = 0;
        if (wantStereo)
            panGains(slots[j], gl, gr);
        for (unsigned k = 0; k < BLOCK; k++) {
            float v = 0;
            if (sources[j].a)
                v += (float)sources[j].a[k];
            if (sources[j].b)
                v += (float)sources[j].b[k];
            if (wantMono)
                mono[k] += v;
            if (wantStereo) {
                left[k] += v * gl;
                right[k] += v * gr;
            }
        }
    }

    auto toInt16 = [](float v) {
        // The limiter has already put this inside of the ceiling
        return (int16_t)std::lrintf(std::max(-32768.0f, std::min(32767.0f, v)));
    };

    if (wantMono) {
        float* ch[1] = { mono };
        _monoLimiter.process(ch, BLOCK);
        int16_t out[BLOCK];
        for (unsigned k = 0; k < BLOCK; k++)
            out[k] = toInt16(mono[k]);
        for (auto& s : _monoSinks)
            s(out, BLOCK);
    }
    if (wantStereo) {
        float* ch[2] = { left, right };
        _stereoLimiter.process(ch, BLOCK);
        int16_t out[BLOCK * 2];
        for (unsigned k = 0; k < BLOCK; k++) {
            out[2 * k] = toInt16(left[k]);
            out[2 * k + 1] = toInt16(right[k]);
        }
        for (auto& s : _stereoSinks)
            s(out, BLOCK);
    }
}

    }
}
