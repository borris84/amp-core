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
#include <cmath>
#include <algorithm>
#include <cctype>
#include <cstdlib>

#include "StreamMixer.h"

using namespace std;

namespace kc1fsz {
    namespace amp {

StreamMixer::StreamMixer() 
:   _monoLimiter(1),
    _stereoLimiter(2) {
}

float StreamMixer::slotPosition(unsigned slot) {
    // Centre, then hard left, hard right, half left, half right, a third left...
    if (slot == 0)
        return 0;
    const unsigned n = slot - 1;
    const float amount = 1.0f / (float)(n / 2 + 1);
    return (n % 2 == 0) ? -amount : amount;
}

void StreamMixer::gainsFor(float pos, float& left, float& right) {
    // Constant power: the level is the same wherever the call is
    pos = std::max(-1.0f, std::min(1.0f, pos));
    const float theta = (pos + 1.0f) * (float)M_PI / 4.0f;
    left = std::cos(theta);
    right = std::sin(theta);
}

void StreamMixer::panGains(unsigned slot, float& left, float& right) {
    gainsFor(slotPosition(slot), left, right);
}

static bool isBlocked(float pos, const std::vector<float>& blocked) {
    for (float b : blocked)
        if (std::fabs(pos - b) < 0.005f)
            return true;
    return false;
}

unsigned StreamMixer::_slotFor(unsigned id, const std::vector<float>& blocked) {
    for (unsigned i = 0; i < _slotOwner.size(); i++)
        if (_slotOwner[i] == id)
            return i;
    for (unsigned i = 0; i < _slotOwner.size(); i++) {
        if (_slotOwner[i] == NO_OWNER && !isBlocked(slotPosition(i), blocked)) {
            _slotOwner[i] = id;
            return i;
        }
    }
    // (positions that a fixed node is using are left empty)
    while (isBlocked(slotPosition(_slotOwner.size()), blocked))
        _slotOwner.push_back(NO_OWNER);
    _slotOwner.push_back(id);
    return _slotOwner.size() - 1;
}

std::map<std::string, float> StreamMixer::parsePositions(const std::string& text,
    std::vector<std::string>& errors) {
    std::map<std::string, float> out;
    std::string item;
    auto take = [&](const std::string& e) {
        if (e.empty())
            return;
        const size_t sep = e.find_first_of(":=");
        const std::string node = sep == std::string::npos ? e : e.substr(0, sep);
        const std::string val = sep == std::string::npos ? "" : e.substr(sep + 1);
        bool nodeOk = !node.empty() && node.size() <= 15;
        for (char c : node)
            nodeOk &= (isalnum((unsigned char)c) || c == '-' || c == '_');
        char* end = nullptr;
        const double v = val.empty() ? 0 : strtod(val.c_str(), &end);
        if (!nodeOk || val.empty() || !end || *end != 0 || v < -100 || v > 100) {
            errors.push_back("\"" + e + "\" should be node:position, the position from -100 (left) to 100 (right)");
            return;
        }
        out[node] = (float)(v / 100.0);
    };
    for (char c : text + ",") {
        if (c == ',' || c == ' ' || c == ';' || c == '\n') {
            take(item);
            item.clear();
        } else
            item += c;
    }
    return out;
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

    // New fixed positions (from another thread)
    if (_posChanged.exchange(false)) {
        std::lock_guard<std::mutex> g(_posMutex);
        _fixed = _pendingFixed;
    }

    const unsigned n = std::min(count, 64u);

    // Nodes with a fixed position, and the positions they are using now
    float fixedPos[64];
    bool fixed[64];
    std::vector<float> blocked;
    for (unsigned j = 0; j < n; j++) {
        fixed[j] = false;
        if (!_fixed.empty() && sources[j].name) {
            auto it = _fixed.find(sources[j].name);
            if (it != _fixed.end()) {
                fixed[j] = true;
                fixedPos[j] = it->second;
                blocked.push_back(it->second);
            }
        }
    }

    // Release the positions of any calls that have gone (or that now have a 
    // fixed position), and of any that are where a fixed node now is: they 
    // are placed again below.
    for (unsigned i = 0; i < _slotOwner.size(); i++) {
        if (_slotOwner[i] == NO_OWNER)
            continue;
        bool found = false;
        for (unsigned j = 0; j < n; j++) {
            if (sources[j].id == _slotOwner[i] && !fixed[j]) {
                found = true;
                break;
            }
        }
        if (!found || isBlocked(slotPosition(i), blocked))
            _slotOwner[i] = NO_OWNER;
    }
    // Calls that connected on this tick are placed in the order they appear
    unsigned slots[64];
    for (unsigned j = 0; j < n; j++)
        slots[j] = fixed[j] ? 0 : _slotFor(sources[j].id, blocked);

    float mono[BLOCK] = { 0 };
    float left[BLOCK] = { 0 };
    float right[BLOCK] = { 0 };
    const bool wantStereo = !_stereoSinks.empty();
    const bool wantMono = !_monoSinks.empty();

    for (unsigned j = 0; j < n; j++) {
        if (sources[j].a == nullptr && sources[j].b == nullptr)
            continue;
        float gl = 0, gr = 0;
        if (wantStereo) {
            if (fixed[j])
                gainsFor(fixedPos[j], gl, gr);
            else
                panGains(slots[j], gl, gr);
        }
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
