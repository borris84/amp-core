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
 *
 * RX timeout: a connection that transmits too long (a stuck key, a phone in
 * a pocket) is muted until it stops, and told so. Runs on the loop thread.
 */
#include <cmath>

#include "kc1fsz-tools/Log.h"

#include "Bridge.h"

using namespace std;

namespace kc1fsz {
    namespace amp {

static const char* DEFAULT_MESSAGE = "Your transmission timed out.";

// A short tone (1 kHz, 250 ms, -12 dBFS) for the others when nothing else is given
static vector<PCM16Frame> defaultBeep() {
    vector<PCM16Frame> frames;
    const unsigned n = 250 / 20;
    for (unsigned f = 0; f < n; f++) {
        int16_t pcm[BLOCK_SIZE_48K];
        for (unsigned i = 0; i < BLOCK_SIZE_48K; i++) {
            const unsigned k = f * BLOCK_SIZE_48K + i;
            // (5 ms ramps so it doesn't click)
            const double ramp = std::min(1.0, std::min(k, n * BLOCK_SIZE_48K - k) / 240.0);
            pcm[i] = (int16_t)(0.25 * 32767.0 * ramp * sin(2.0 * M_PI * 1000.0 * k / 48000.0));
        }
        frames.push_back(PCM16Frame(pcm, BLOCK_SIZE_48K));
    }
    return frames;
}

void Bridge::setRxTimeout(unsigned limitSec, unsigned dropSec,
    const vector<PCM16Frame>& messageAudio, const string& messageText,
    const vector<PCM16Frame>& beepAudio, const string& beepText) {
    _rxLimitSec = limitSec;
    _rxDropSec = dropSec;
    _rxMessageAudio = messageAudio;
    _rxMessageText = messageText.empty() && messageAudio.empty() ? DEFAULT_MESSAGE : messageText;
    _rxBeepAudio = beepAudio.empty() && beepText.empty() ? defaultBeep() : beepAudio;
    _rxBeepText = beepText;
}

void Bridge::_rxTimeoutMessage(BridgeCall& call) {
    if (!_rxMessageAudio.empty())
        call.playFrames(_rxMessageAudio);
    else
        call.requestTTS(_rxMessageText.c_str());
}

void Bridge::_rxTimeoutTick() {
    if (_rxLimitSec == 0)
        return;
    const uint64_t now = _clock.timeMs();
    for (unsigned i = 0; i < _calls.size(); i++) {
        BridgeCall& c = _calls[i];
        // Only the nodes and apps connected here: not trunks between hubs, not
        // our own internal calls, not parrot sessions (they have their own limit)
        if (!c.isActive() || !c.isNormal() || c.isTrunk() || c.isPermanent()) {
            if (c._rxMuted) {
                c._rxMuted = false;
                c._rxTimeout = BridgeCall::RxTimeout::NONE;
            }
            continue;
        }
        switch (c._rxTimeout) {
        case BridgeCall::RxTimeout::NONE:
            if (c.keyedForMs(now) >= (uint64_t)_rxLimitSec * 1000) {
                c._rxTimeout = BridgeCall::RxTimeout::MUTED;
                c._rxMuted = true;
                c._rxTimeoutMs = now;
                _log.info("RX timeout: %s has transmitted for %u s, muted until it stops",
                    c.getRemoteNodeNumber().c_str(), _rxLimitSec);
                if (_stats)
                    _stats->addTimeout();
                _rxTimeoutMessage(c);
                // The others in its channel get the beep
                for (unsigned j = 0; j < _calls.size(); j++) {
                    BridgeCall& o = _calls[j];
                    if (j == i || !o.isActive() || !o.isNormal() || o.getChannel() != c.getChannel())
                        continue;
                    if (!_rxBeepAudio.empty())
                        o.playFramesOver(_rxBeepAudio);
                    else
                        o.requestTTS(_rxBeepText.c_str());
                }
            }
            break;
        case BridgeCall::RxTimeout::MUTED:
            if (!c.isTransmitting()) {
                // Said again, for half-duplex nodes that couldn't hear it while
                // they were transmitting
                c._rxTimeout = BridgeCall::RxTimeout::REPEATING;
                _log.info("RX timeout: %s stopped transmitting", c.getRemoteNodeNumber().c_str());
                _rxTimeoutMessage(c);
            } else if (_rxDropSec > 0 && now - c._rxTimeoutMs >= (uint64_t)_rxDropSec * 1000) {
                _log.info("RX timeout: %s is still transmitting after %u s, dropped",
                    c.getRemoteNodeNumber().c_str(), _rxDropSec);
                _dropCallOf(c);
                c._rxTimeout = BridgeCall::RxTimeout::NONE;
            }
            break;
        case BridgeCall::RxTimeout::REPEATING:
            if (!c.isPlayingMessage()) {
                c._rxTimeout = BridgeCall::RxTimeout::NONE;
                c._rxMuted = false;
                _log.info("RX timeout: %s is heard again", c.getRemoteNodeNumber().c_str());
            }
            break;
        }
    }
}

    }
}
