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

#include <atomic>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "AudioFilter.h"
#include "AudioDsp.h"
#include "BrickWallLimiter.h"

namespace kc1fsz {
    namespace amp {

/**
 * Audio processing for a node's radio (or its microphone and speaker): one chain for what 
 * the node hears (receive), and one for what is heard from the node (transmit), each with
 * its own settings. Everything is off until it is turned on.
 *
 * The settings are in the configuration file:
 *
 *   "audio": { "rx": { settings of a chain }, "tx": { the same }, "radio": { ... } },
 *   "audioPresets": { "name": { settings of a chain }, ... }
 *
 * The names of the settings are the ones of USBRadioPlus. What there is, with its limits and
 * where it starts, is in one table in AudioProcessing.cpp, which the web page is made from too.
 */
class AudioProcessing : public RadioAudio {
public:

    /** @param radio There is a radio that may need emphasis and PL filtering (amp-server) */
    AudioProcessing(bool radio);

    /** Takes the settings from the configuration. Goes on without a break in the audio. */
    void apply(const nlohmann::json& cfg);

    // ----- For the web page (from any thread)

    /** The table of the settings, and the presets that come with the program */
    nlohmann::json describe() const;
    /** 
     * Settings with everything in them and nothing out of its limits.
     * @param section "rx", "tx" or "radio" 
     */
    static nlohmann::json complete(const std::string& section, const nlohmann::json& settings);
    /** What it is doing right now */
    nlohmann::json meters() const;

    // ----- RadioAudio

    bool isRxOn() const override { return _rx.isOn() || _deemphasis || _pl != 0; }
    void rxStart(uint32_t gapMs) override;
    void rxBefore(float* x, unsigned n) override;
    void rxAfter(float* x, unsigned n) override;
    bool rxForDtmf(int16_t* pcm48k, unsigned n) override;
    bool isTxOn() const override { return _tx.isOn(); }
    void txStart(uint32_t gapMs) override { _tx.start(gapMs); }
    void txProcess(int16_t* pcm48k, unsigned n) override;
    void outStart() override;
    void outProcess(int16_t* pcm48k, unsigned n) override;

private:

    static constexpr unsigned MAX = 960;

    /** What the meters show. Written by the audio thread. */
    struct Meters {
        std::atomic<bool> on = false;
        // Goes up with each update
        std::atomic<unsigned> count = 0;
        std::atomic<float> inPeak = -96, inLufs = -200, outPeak = -96, outLufs = -200;
        // Gain now (AGC), or the most that it was turned down lately, in dB
        std::atomic<float> agc = 0, expander = 0, deesser = 0, compressor = 0, limiter = 0, peakLimiter = 0;
    };

    class Chain {
    public:
        Chain(bool transmit) : _transmit(transmit) { }
        void apply(const nlohmann::json& complete);
        bool isOn() const { return _on; }
        void start(uint32_t gapMs);
        // (1.0 is full scale)
        void before(double* x, unsigned n);
        void after(double* x, unsigned n);
        nlohmann::json meters() const;
    private:
        struct Dynamics {
            bool on = false, bands = false;
            double makeup[3] = { 1, 1, 1 }, fullMakeup = 1;
            dsp::Crossover crossover;
            dsp::Compressor band[3], full;
            // (what the full band one listens to)
            bool filtered = false;
            dsp::Biquad detectorLow, detectorHigh;
            void process(double* x, unsigned n);
            void start(uint32_t gapMs);
            float takeDb();
        };
        void _bandPass(double* x, unsigned n);
        void _publish();
        const bool _transmit;
        bool _on = false;
        double _inGain = 1, _outGain = 1;
        std::vector<int> _order;
        bool _bandPassLow = false, _bandPassHigh = false;
        dsp::SteepFilter _low, _high;
        bool _eq = false;
        dsp::Biquad _eqLow, _eqMid, _eqHigh;
        bool _expanderOn = false;
        dsp::Expander _expander;
        dsp::Biquad _exLow, _exHigh;
        bool _agcOn = false;
        dsp::Agc _agc;
        bool _deesserOn = false;
        dsp::Deesser _deesser;
        Dynamics _compressor, _limiter;
        bool _peakOn = false;
        dsp::PeakLimiter _peak;
        // Meters
        dsp::LoudnessMeter _inMeter, _outMeter;
        double _inPeak = 0, _outPeak = 0;
        unsigned _samples = 0;
        Meters _m;
    };

    const bool _radio;
    Chain _rx, _tx;

    bool _deemphasis = false, _preemphasis = false;
    // 0: none, 1: high-pass, 2: notch
    int _pl = 0;
    dsp::Emphasis _de, _deDtmf, _pre;
    dsp::SteepFilter _plHigh, _outLow;
    bool _outLowOn = false;
    static constexpr unsigned NOTCHES = 4;
    dsp::Biquad _plNotch[NOTCHES];
    // Pre-emphasis makes peaks: they never go over full scale
    BrickWallLimiter _outLimiter;
};

    }
}
