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
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>

#include "AudioProcessing.h"

using json = nlohmann::json;

// The presets that come with the program: www/audio-presets.json, built in like the web pages
extern unsigned char _amp_core_www_audio_presets_json[];
extern unsigned int _amp_core_www_audio_presets_json_len;

namespace kc1fsz {
    namespace amp {

using namespace dsp;

struct Param {
    const char* key;
    const char* label;
    const char* stage;
    // B: on or off, N: a number, C: a choice (help is "value|name|..."), T: a PL tone
    char type;
    double min, max, start, step;
    const char* unit;
    const char* help;
    // Only used when this is so ("setting=value")
    const char* when;
};

// The settings of a chain. The numbers that they start with are the ones that USBRadioPlus's
// example has for the receiver (except for the peak limiter, which is on).
static const Param CHAIN[] = {
    { "input_gain_db", "Input Gain", "levels", 'N', -30, 30, 0, 0.5, "dB", "Before everything else.", "" },
    { "output_gain_db", "Output Gain", "levels", 'N', -30, 30, 0, 0.5, "dB", "After the stages, before the peak limiter.", "" },
    { "bandpass_enabled", "Band-Pass Filter", "bandpass", 'B', 0, 1, 0, 1, "", "", "" },
    { "bandpass_highpass_hz", "Cut Below", "bandpass", 'N', 0, 1000, 100, 10, "Hz", "0 is off.", "" },
    { "bandpass_lowpass_hz", "Cut Above", "bandpass", 'N', 0, 20000, 5000, 100, "Hz", "0 is off. Otherwise at least 1000.", "" },
    { "equalizer_enabled", "Equalizer", "equalizer", 'B', 0, 1, 1, 1, "", "", "" },
    { "equalizer_low_gain_db", "Low Gain", "equalizer", 'N', -24, 24, 2, 0.5, "dB", "Below the low frequency.", "" },
    { "equalizer_low_frequency_hz", "Low Frequency", "equalizer", 'N', 20, 5000, 500, 10, "Hz", "", "" },
    { "equalizer_low_slope", "Low Slope", "equalizer", 'N', 0.1, 1, 0.7, 0.1, "", "1 is the steepest.", "" },
    { "equalizer_mid_gain_db", "Middle Gain", "equalizer", 'N', -24, 24, -0.5, 0.5, "dB", "Around the middle frequency.", "" },
    { "equalizer_mid_frequency_hz", "Middle Frequency", "equalizer", 'N', 50, 15000, 1000, 10, "Hz", "", "" },
    { "equalizer_mid_width_octaves", "Middle Width", "equalizer", 'N', 0.1, 6, 1, 0.1, "octaves", "", "" },
    { "equalizer_high_gain_db", "High Gain", "equalizer", 'N', -24, 24, -1, 0.5, "dB", "Above the high frequency.", "" },
    { "equalizer_high_frequency_hz", "High Frequency", "equalizer", 'N', 200, 18000, 2000, 50, "Hz", "", "" },
    { "equalizer_high_slope", "High Slope", "equalizer", 'N', 0.1, 1, 0.7, 0.1, "", "1 is the steepest.", "" },
    { "expander_enabled", "Expander", "expander", 'B', 0, 1, 1, 1, "", "", "" },
    { "expander_threshold_dbfs", "Threshold", "expander", 'N', -100, -10, -55, 1, "dBFS", "What is quieter than this is turned down.", "" },
    { "expander_ratio", "Ratio", "expander", 'N', 1, 10, 1.5, 0.1, "to 1", "", "" },
    { "expander_max_attenuation_db", "Most Reduction", "expander", 'N', 0, 40, 9, 1, "dB", "", "" },
    { "expander_attack_ms", "Attack", "expander", 'N', 1, 1000, 25, 1, "ms", "How fast it opens.", "" },
    { "expander_release_ms", "Release", "expander", 'N', 1, 9000, 750, 10, "ms", "How fast it closes.", "" },
    { "expander_sidechain_highpass_hz", "Listen Above", "expander", 'N', 0, 5000, 300, 10, "Hz", "The part of the audio that opens it. 0 is all.", "" },
    { "expander_sidechain_lowpass_hz", "Listen Below", "expander", 'N', 0, 20000, 1500, 10, "Hz", "0 is all.", "" },
    { "agc_enabled", "AGC (Loudness)", "agc", 'B', 0, 1, 1, 1, "", "", "" },
    { "agc_target_lufs", "Target Loudness", "agc", 'N', -40, -3, -23, 0.5, "LUFS", "", "" },
    { "agc_max_gain_db", "Most Gain", "agc", 'N', 0, 30, 6, 0.5, "dB", "", "" },
    { "agc_max_attenuation_db", "Most Reduction", "agc", 'N', 0, 60, 6, 0.5, "dB", "", "" },
    { "agc_loudness_window_ms", "Loudness Window", "agc", 'N', 400, 3000, 400, 100, "ms", "How much audio it looks back at.", "" },
    { "agc_gain_increase_db_per_second", "Gain Goes Up By", "agc", 'N', 0.1, 100, 2, 0.1, "dB per second", "", "" },
    { "agc_gain_decrease_db_per_second", "Gain Goes Down By", "agc", 'N', 0.1, 100, 6, 0.1, "dB per second", "", "" },
    { "agc_activity_threshold_dbfs", "Speech Threshold", "agc", 'N', -100, -3, -50, 1, "dBFS", "Audio quieter than this doesn't change the gain. Set it over the background noise.", "" },
    { "agc_activity_hysteresis_db", "Speech Hysteresis", "agc", 'N', 0, 12, 3, 0.5, "dB", "", "" },
    { "agc_hold_ms", "Hold", "agc", 'N', 0, 10000, 500, 50, "ms", "The wait before the gain goes up.", "" },
    { "agc_deadband_db", "Dead Band", "agc", 'N', 0, 6, 1, 0.5, "dB", "This close to the target the gain stays.", "" },
    { "deesser_enabled", "De-esser", "deesser", 'B', 0, 1, 0, 1, "", "", "" },
    { "deesser_frequency_hz", "Frequency", "deesser", 'N', 1000, 12000, 4000, 100, "Hz", "", "" },
    { "deesser_width_octaves", "Width", "deesser", 'N', 0.1, 4, 1, 0.1, "octaves", "", "" },
    { "deesser_threshold_dbfs", "Threshold", "deesser", 'N', -60, 0, -18, 1, "dBFS", "", "" },
    { "deesser_ratio", "Ratio", "deesser", 'N', 1, 20, 3, 0.5, "to 1", "", "" },
    { "deesser_max_reduction_db", "Most Reduction", "deesser", 'N', 2, 24, 4, 0.5, "dB", "", "" },
    { "deesser_attack_ms", "Attack", "deesser", 'N', 0.1, 1000, 2, 0.1, "ms", "", "" },
    { "deesser_release_ms", "Release", "deesser", 'N', 1, 2000, 60, 1, "ms", "", "" },
    { "compressor_enabled", "Compressor", "compressor", 'B', 0, 1, 1, 1, "", "", "" },
    { "compressor_bands", "Bands", "compressor", 'C', 1, 3, 3, 2, "", "1|One, for all of the audio|3|Three: low, middle and high", "" },
    { "compressor_low_crossover_hz", "Low Band Up To", "compressor", 'N', 100, 2000, 500, 10, "Hz", "", "compressor_bands=3" },
    { "compressor_high_crossover_hz", "High Band From", "compressor", 'N', 200, 5000, 2000, 10, "Hz", "", "compressor_bands=3" },
    { "compressor_low_threshold_dbfs", "Low Threshold", "compressor", 'N', -60, 0, -6, 0.5, "dBFS", "", "compressor_bands=3" },
    { "compressor_low_ratio", "Low Ratio", "compressor", 'N', 1, 20, 2.5, 0.5, "to 1", "", "compressor_bands=3" },
    { "compressor_low_makeup_gain_db", "Low Makeup Gain", "compressor", 'N', -30, 30, 0, 0.5, "dB", "", "compressor_bands=3" },
    { "compressor_low_knee_db", "Low Knee", "compressor", 'N', 0, 18, 9, 1, "dB", "", "compressor_bands=3" },
    { "compressor_low_attack_ms", "Low Attack", "compressor", 'N', 1, 1000, 100, 1, "ms", "", "compressor_bands=3" },
    { "compressor_low_release_ms", "Low Release", "compressor", 'N', 1, 9000, 800, 10, "ms", "", "compressor_bands=3" },
    { "compressor_mid_threshold_dbfs", "Middle Threshold", "compressor", 'N', -60, 0, -6, 0.5, "dBFS", "", "compressor_bands=3" },
    { "compressor_mid_ratio", "Middle Ratio", "compressor", 'N', 1, 20, 2.5, 0.5, "to 1", "", "compressor_bands=3" },
    { "compressor_mid_makeup_gain_db", "Middle Makeup Gain", "compressor", 'N', -30, 30, 0, 0.5, "dB", "", "compressor_bands=3" },
    { "compressor_mid_knee_db", "Middle Knee", "compressor", 'N', 0, 18, 9, 1, "dB", "", "compressor_bands=3" },
    { "compressor_mid_attack_ms", "Middle Attack", "compressor", 'N', 1, 1000, 100, 1, "ms", "", "compressor_bands=3" },
    { "compressor_mid_release_ms", "Middle Release", "compressor", 'N', 1, 9000, 800, 10, "ms", "", "compressor_bands=3" },
    { "compressor_high_threshold_dbfs", "High Threshold", "compressor", 'N', -60, 0, -6, 0.5, "dBFS", "", "compressor_bands=3" },
    { "compressor_high_ratio", "High Ratio", "compressor", 'N', 1, 20, 2.5, 0.5, "to 1", "", "compressor_bands=3" },
    { "compressor_high_makeup_gain_db", "High Makeup Gain", "compressor", 'N', -30, 30, 0, 0.5, "dB", "", "compressor_bands=3" },
    { "compressor_high_knee_db", "High Knee", "compressor", 'N', 0, 18, 9, 1, "dB", "", "compressor_bands=3" },
    { "compressor_high_attack_ms", "High Attack", "compressor", 'N', 1, 1000, 100, 1, "ms", "", "compressor_bands=3" },
    { "compressor_high_release_ms", "High Release", "compressor", 'N', 1, 9000, 800, 10, "ms", "", "compressor_bands=3" },
    { "compressor_threshold_dbfs", "Threshold", "compressor", 'N', -60, 0, -6, 0.5, "dBFS", "", "compressor_bands=1" },
    { "compressor_ratio", "Ratio", "compressor", 'N', 1, 20, 2.5, 0.5, "to 1", "", "compressor_bands=1" },
    { "compressor_makeup_gain_db", "Makeup Gain", "compressor", 'N', -30, 30, 0, 0.5, "dB", "", "compressor_bands=1" },
    { "compressor_attack_ms", "Attack", "compressor", 'N', 1, 1000, 100, 1, "ms", "", "compressor_bands=1" },
    { "compressor_release_ms", "Release", "compressor", 'N', 1, 9000, 800, 10, "ms", "", "compressor_bands=1" },
    { "compressor_sidechain_highpass_hz", "Listen Above", "compressor", 'N', 0, 5000, 800, 10, "Hz", "The part of the audio that sets the gain. 0 is all.", "compressor_bands=1" },
    { "compressor_sidechain_lowpass_hz", "Listen Below", "compressor", 'N', 0, 20000, 1500, 10, "Hz", "0 is all.", "compressor_bands=1" },
    { "limiter_enabled", "Band Limiter", "limiter", 'B', 0, 1, 1, 1, "", "", "" },
    { "limiter_bands", "Bands", "limiter", 'C', 1, 3, 3, 2, "", "1|One, for all of the audio|3|Three: low, middle and high", "" },
    { "limiter_low_crossover_hz", "Low Band Up To", "limiter", 'N', 100, 2000, 500, 10, "Hz", "", "limiter_bands=3" },
    { "limiter_high_crossover_hz", "High Band From", "limiter", 'N', 200, 5000, 2000, 10, "Hz", "", "limiter_bands=3" },
    { "limiter_low_threshold_dbfs", "Low Threshold", "limiter", 'N', -60, 0, -1, 0.5, "dBFS", "", "limiter_bands=3" },
    { "limiter_low_ratio", "Low Ratio", "limiter", 'N', 1, 20, 10, 0.5, "to 1", "", "limiter_bands=3" },
    { "limiter_low_knee_db", "Low Knee", "limiter", 'N', 0, 18, 6, 1, "dB", "", "limiter_bands=3" },
    { "limiter_low_attack_ms", "Low Attack", "limiter", 'N', 0.1, 1000, 50, 1, "ms", "", "limiter_bands=3" },
    { "limiter_low_release_ms", "Low Release", "limiter", 'N', 1, 9000, 300, 10, "ms", "", "limiter_bands=3" },
    { "limiter_mid_threshold_dbfs", "Middle Threshold", "limiter", 'N', -60, 0, -1, 0.5, "dBFS", "", "limiter_bands=3" },
    { "limiter_mid_ratio", "Middle Ratio", "limiter", 'N', 1, 20, 10, 0.5, "to 1", "", "limiter_bands=3" },
    { "limiter_mid_knee_db", "Middle Knee", "limiter", 'N', 0, 18, 6, 1, "dB", "", "limiter_bands=3" },
    { "limiter_mid_attack_ms", "Middle Attack", "limiter", 'N', 0.1, 1000, 10, 1, "ms", "", "limiter_bands=3" },
    { "limiter_mid_release_ms", "Middle Release", "limiter", 'N', 1, 9000, 100, 10, "ms", "", "limiter_bands=3" },
    { "limiter_high_threshold_dbfs", "High Threshold", "limiter", 'N', -60, 0, -1, 0.5, "dBFS", "", "limiter_bands=3" },
    { "limiter_high_ratio", "High Ratio", "limiter", 'N', 1, 20, 20, 0.5, "to 1", "", "limiter_bands=3" },
    { "limiter_high_knee_db", "High Knee", "limiter", 'N', 0, 18, 6, 1, "dB", "", "limiter_bands=3" },
    { "limiter_high_attack_ms", "High Attack", "limiter", 'N', 0.1, 1000, 1, 1, "ms", "", "limiter_bands=3" },
    { "limiter_high_release_ms", "High Release", "limiter", 'N', 1, 9000, 50, 10, "ms", "", "limiter_bands=3" },
    { "limiter_threshold_dbfs", "Threshold", "limiter", 'N', -60, 0, -1.5, 0.5, "dBFS", "", "limiter_bands=1" },
    { "limiter_ratio", "Ratio", "limiter", 'N', 1, 20, 20, 0.5, "to 1", "", "limiter_bands=1" },
    { "limiter_knee_db", "Knee", "limiter", 'N', 0, 18, 0, 1, "dB", "", "limiter_bands=1" },
    { "limiter_attack_ms", "Attack", "limiter", 'N', 0.1, 1000, 1, 1, "ms", "", "limiter_bands=1" },
    { "limiter_release_ms", "Release", "limiter", 'N', 1, 9000, 50, 10, "ms", "", "limiter_bands=1" },
    { "lookahead_limiter_enabled", "Peak Limiter", "peak", 'B', 0, 1, 1, 1, "", "The last stage: nothing gets over its ceiling.", "" },
    { "lookahead_limiter_ceiling_dbfs", "Ceiling", "peak", 'N', -30, -0.1, -3, 0.1, "dBFS", "", "" },
    { "lookahead_limiter_lookahead_ms", "Look-Ahead", "peak", 'N', 0.1, 20, 5, 0.1, "ms", "The audio is this much later.", "" },
    { "lookahead_limiter_release_ms", "Release", "peak", 'N', 1, 8000, 100, 10, "ms", "", "" },
    { "lookahead_limiter_true_peak", "Peaks Between Samples", "peak", 'B', 0, 1, 1, 1, "", "Also limits the peaks that only show up when the audio is played (true peaks).", "" },
};

static const Param RADIO[] = {
    { "deemphasis_enabled", "De-Emphasis", "receive", 'B', 0, 1, 0, 1, "", "For audio straight from the discriminator (flat, 9600 baud output). Not for a speaker output.", "" },
    { "deemphasis_corner_hz", "De-Emphasis Corner", "receive", 'N', 50, 500, 300, 10, "Hz", "", "" },
    { "pl_filter", "PL Filter", "receive", 'C', 0, 2, 0, 1, "", "0|Off|1|High-pass: takes out all tones below its frequency|2|Notch: takes out one tone", "" },
    { "pl_highpass_hz", "High-Pass Frequency", "receive", 'N', 50, 500, 250, 10, "Hz", "PL tones go up to 254 Hz.", "pl_filter=1" },
    { "pl_tone_hz", "Tone", "receive", 'T', 50, 300, 100, 0.1, "Hz", "", "pl_filter=2" },
    { "pl_notch_width_hz", "Notch Width", "receive", 'N', 0.2, 10, 5, 0.1, "Hz", "", "pl_filter=2" },
    { "preemphasis_enabled", "Pre-Emphasis", "transmit", 'B', 0, 1, 0, 1, "", "For a radio whose input goes straight to the modulator (flat, 9600 baud input). Not for a microphone input. It is on all that is sent, with speech and tones.", "" },
    { "preemphasis_corner_hz", "Pre-Emphasis Corner", "transmit", 'N', 50, 500, 300, 10, "Hz", "", "" },
    { "preemphasis_lowpass_hz", "Cut Above", "transmit", 'N', 0, 10000, 5000, 100, "Hz", "Only with pre-emphasis, which makes high frequencies louder. 0 is off, otherwise at least 1000.", "" },
};

// The stages in the order that they are shown in. The ones that can be moved are first.
static const char* const STAGES[][2] = {
    { "equalizer", "Equalizer" },
    { "expander", "Expander" },
    { "agc", "AGC" },
    { "deesser", "De-esser" },
    { "compressor", "Compressor" },
    { "limiter", "Band Limiter" }
};
static const int STAGE_COUNT = 6;
enum { EQUALIZER, EXPANDER, AGC, DEESSER, COMPRESSOR, LIMITER };

/** On, or a number: from the JSON type for it, or a string (edited by hand) */
static bool readValue(const json& v, char type, double& out) {
    if (v.is_boolean())
        out = v.get<bool>() ? 1 : 0;
    else if (v.is_number())
        out = v.get<double>();
    else if (v.is_string()) {
        std::string s = v.get<std::string>();
        std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return std::tolower(c); });
        if (type == 'B' && (s == "yes" || s == "on" || s == "true"))
            out = 1;
        else if (type == 'B' && (s == "no" || s == "off" || s == "false"))
            out = 0;
        // (no "nan" or "inf")
        else if (s.empty() || s.size() > 20 || s.find_first_not_of("0123456789.-+") != std::string::npos)
            return false;
        else {
            char* end;
            out = strtod(s.c_str(), &end);
            if (*end)
                return false;
        }
    } 
    else 
        return false;
    // (also for what JSON makes of 1e999)
    return std::abs(out) < 1e9;
}

template<size_t N>
static json completeTable(const Param (&table)[N], const json& given) {
    json o = json::object();
    for (const Param& p : table) {
        double v = p.start;
        if (!given.is_object() || !given.contains(p.key) || !readValue(given[p.key], p.type, v))
            v = p.start;
        v = std::clamp(v, p.min, p.max);
        if (p.type == 'B')
            o[p.key] = v != 0;
        else if (p.type == 'C')
            // (of 1 and 3, 2 isn't one)
            o[p.key] = (int)(p.min + p.step * std::floor((v - p.min) / p.step));
        else
            o[p.key] = v;
    }
    return o;
}

static std::vector<int> parseOrder(const std::string& s) {
    std::vector<int> order;
    auto add = [&order](int i) {
        if (std::find(order.begin(), order.end(), i) == order.end())
            order.push_back(i);
    };
    std::string word;
    for (size_t i = 0; i <= s.size(); i++) {
        if (i < s.size() && isalpha((unsigned char)s[i]))
            word += (char)tolower((unsigned char)s[i]);
        else {
            for (int k = 0; k < STAGE_COUNT; k++)
                if (word == STAGES[k][0])
                    add(k);
            word.clear();
        }
    }
    // The ones that it leaves out are last
    for (int k = 0; k < STAGE_COUNT; k++)
        add(k);
    return order;
}

json AudioProcessing::complete(const std::string& section, const json& given) {
    if (section == "radio") {
        json o = completeTable(RADIO, given);
        double low = o["preemphasis_lowpass_hz"];
        if (low > 0)
            o["preemphasis_lowpass_hz"] = std::max(low, 1000.0);
        return o;
    }
    json o = completeTable(CHAIN, given);
    double v = 0;
    o["enabled"] = given.is_object() && given.contains("enabled") && 
        readValue(given["enabled"], 'B', v) && v != 0;
    std::string order;
    if (given.is_object() && given.contains("stage_order") && given["stage_order"].is_string())
        order = given["stage_order"].get<std::string>();
    std::string s;
    for (int k : parseOrder(order))
        s += (s.empty() ? "" : ",") + std::string(STAGES[k][0]);
    o["stage_order"] = s;
    // The filters need some room between them
    const double low = o["bandpass_lowpass_hz"];
    if (low > 0)
        o["bandpass_lowpass_hz"] = std::max(low, 1000.0);
    for (const std::string p : { "compressor", "limiter" }) {
        const double from = o[p + "_low_crossover_hz"], to = o[p + "_high_crossover_hz"];
        o[p + "_high_crossover_hz"] = std::max(to, from * 1.25);
    }
    return o;
}

template<size_t N>
static json describeTable(const Param (&table)[N]) {
    json a = json::array();
    for (const Param& p : table)
        a.push_back({ { "key", p.key }, { "label", p.label }, { "stage", p.stage }, 
            { "type", std::string(1, p.type) }, { "min", p.min }, { "max", p.max }, { "start", p.start }, 
            { "step", p.step }, { "unit", p.unit }, { "help", p.help }, { "when", p.when } });
    return a;
}

json AudioProcessing::describe() const {
    json o;
    o["chain"] = describeTable(CHAIN);
    o["radio"] = _radio ? describeTable(RADIO) : json::array();
    o["stages"] = json::array();
    for (const auto& s : STAGES)
        o["stages"].push_back({ { "id", s[0] }, { "name", s[1] } });
    // [ { "name", "description", "settings" } ]
    o["presets"] = json::array();
    const json file = json::parse(_amp_core_www_audio_presets_json, 
        _amp_core_www_audio_presets_json + _amp_core_www_audio_presets_json_len, nullptr, false);
    if (file.is_object() && file.contains("presets") && file["presets"].is_array())
        for (json p : file["presets"]) {
            if (!p.is_object() || !p.contains("name") || !p["name"].is_string())
                continue;
            p["settings"] = complete("rx", p.value("settings", json::object()));
            p["settings"].erase("enabled");
            o["presets"].push_back(p);
        }
    return o;
}

AudioProcessing::AudioProcessing(bool radio) 
:   _radio(radio), _rx(false), _tx(true), 
    _outLimiter(1, -0.2f, 100.0f, 48000, 48) {
    apply(json::object());
}

void AudioProcessing::apply(const json& cfg) {
    const json audio = cfg.is_object() && cfg.contains("audio") && cfg["audio"].is_object() ? 
        cfg["audio"] : json::object();
    _rx.apply(complete("rx", audio.value("rx", json::object())));
    _tx.apply(complete("tx", audio.value("tx", json::object())));

    const json r = complete("radio", audio.value("radio", json::object()));
    const bool de = _radio && r["deemphasis_enabled"].get<bool>();
    if (de && !_deemphasis) {
        _de.reset();
        _deDtmf.reset();
    }
    _deemphasis = de;
    _de.set(false, r["deemphasis_corner_hz"]);
    _deDtmf.set(false, r["deemphasis_corner_hz"]);
    const int pl = _radio ? r["pl_filter"].get<int>() : 0;
    if (pl != _pl) {
        _plHigh.reset();
        for (Biquad& f : _plNotch) f.reset();
    }
    _pl = pl;
    _plHigh.set(true, r["pl_highpass_hz"]);
    for (Biquad& f : _plNotch) f.notch(r["pl_tone_hz"], r["pl_notch_width_hz"]);
    const bool pre = _radio && r["preemphasis_enabled"].get<bool>();
    if (pre && !_preemphasis) {
        _pre.reset();
        _outLow.reset();
        _outLimiter.reset();
    }
    _preemphasis = pre;
    _pre.set(true, r["preemphasis_corner_hz"]);
    const double low = r["preemphasis_lowpass_hz"];
    _outLowOn = low > 0;
    if (_outLowOn)
        _outLow.set(false, low);
}

json AudioProcessing::meters() const {
    return { { "rx", _rx.meters() }, { "tx", _tx.meters() } };
}

// ----- The radio's part -----------------------------------------------------

// The samples in and out are in int16 units
static void fromInt16(const float* x, double* d, unsigned n) { for (unsigned i = 0; i < n; i++) d[i] = x[i] / 32768.0; }
static void toInt16(const double* d, float* x, unsigned n) { for (unsigned i = 0; i < n; i++) x[i] = (float)(d[i] * 32768.0); }
static void toInt16(const double* d, int16_t* x, unsigned n) { 
    for (unsigned i = 0; i < n; i++) 
        x[i] = (int16_t)std::lround(std::clamp(d[i] * 32768.0, -32767.0, 32767.0)); 
}

void AudioProcessing::rxStart(uint32_t gapMs) {
    _de.reset();
    _plHigh.reset();
    for (Biquad& f : _plNotch) f.reset();
    if (_rx.isOn())
        _rx.start(gapMs);
}

void AudioProcessing::rxBefore(float* x, unsigned n) {
    double d[MAX];
    n = std::min(n, MAX);
    fromInt16(x, d, n);
    if (_deemphasis)
        _de.process(d, n);
    if (_rx.isOn())
        _rx.before(d, n);
    if (_pl == 1)
        _plHigh.process(d, n);
    else if (_pl == 2)
        for (Biquad& f : _plNotch) f.process(d, n);
    toInt16(d, x, n);
}

void AudioProcessing::rxAfter(float* x, unsigned n) {
    if (!_rx.isOn())
        return;
    double d[MAX];
    n = std::min(n, MAX);
    fromInt16(x, d, n);
    _rx.after(d, n);
    toInt16(d, x, n);
}

bool AudioProcessing::rxForDtmf(int16_t* pcm48k, unsigned n) {
    if (!_deemphasis)
        return false;
    double d[MAX];
    n = std::min(n, MAX);
    for (unsigned i = 0; i < n; i++) d[i] = pcm48k[i] / 32768.0;
    _deDtmf.process(d, n);
    toInt16(d, pcm48k, n);
    return true;
}

void AudioProcessing::txProcess(int16_t* pcm48k, unsigned n) {
    double d[MAX];
    n = std::min(n, MAX);
    for (unsigned i = 0; i < n; i++) d[i] = pcm48k[i] / 32768.0;
    _tx.before(d, n);
    _tx.after(d, n);
    toInt16(d, pcm48k, n);
}

void AudioProcessing::outStart() {
    _pre.reset();
    _outLow.reset();
    _outLimiter.reset();
}

void AudioProcessing::outProcess(int16_t* pcm48k, unsigned n) {
    if (!_preemphasis)
        return;
    double d[MAX];
    float f[MAX];
    n = std::min(n, MAX);
    for (unsigned i = 0; i < n; i++) d[i] = pcm48k[i];
    _pre.process(d, n);
    if (_outLowOn)
        _outLow.process(d, n);
    for (unsigned i = 0; i < n; i++) f[i] = (float)d[i];
    float* ch[1] = { f };
    _outLimiter.process(ch, n);
    for (unsigned i = 0; i < n; i++) pcm48k[i] = (int16_t)std::lround(f[i]);
}

// ----- A chain --------------------------------------------------------------

void AudioProcessing::Chain::apply(const json& c) {
    auto num = [&c](const std::string& k) { return c[k].get<double>(); };
    auto is = [&c](const std::string& k) { return c[k].get<bool>(); };

    const bool on = is("enabled");
    const bool wasOn = _on;
    _on = on;
    _m.on = on;
    _inGain = dbToLin(num("input_gain_db"));
    _outGain = dbToLin(num("output_gain_db"));
    _order = parseOrder(c["stage_order"].get<std::string>());

    // What is turned on starts from nothing
    auto turn = [wasOn](bool& state, bool to, auto& part) {
        if (to && !(state && wasOn))
            part.reset();
        state = to;
    };
    const double hp = num("bandpass_highpass_hz"), lp = num("bandpass_lowpass_hz");
    turn(_bandPassHigh, is("bandpass_enabled") && hp > 0, _high);
    turn(_bandPassLow, is("bandpass_enabled") && lp > 0, _low);
    if (hp > 0) _high.set(true, std::max(hp, 10.0));
    if (lp > 0) _low.set(false, lp);

    if (is("equalizer_enabled") && !(_eq && wasOn))
        for (Biquad* f : { &_eqLow, &_eqMid, &_eqHigh }) f->reset();
    _eq = is("equalizer_enabled");
    _eqLow.shelf(false, num("equalizer_low_frequency_hz"), num("equalizer_low_slope"), num("equalizer_low_gain_db"));
    _eqMid.bell(num("equalizer_mid_frequency_hz"), num("equalizer_mid_width_octaves"), num("equalizer_mid_gain_db"));
    _eqHigh.shelf(true, num("equalizer_high_frequency_hz"), num("equalizer_high_slope"), num("equalizer_high_gain_db"));

    // Off is a filter that does nothing
    auto detector = [&num](const std::string& p, Biquad& low, Biquad& high) {
        const double from = num(p + "_sidechain_highpass_hz"), to = num(p + "_sidechain_lowpass_hz");
        if (from > 0) high.highpass(from, 0.707); else high.set(1, 0, 0, 1, 0, 0);
        if (to > 0) low.lowpass(to, 0.707); else low.set(1, 0, 0, 1, 0, 0);
    };
    _expanderOn = is("expander_enabled");
    _expander.set(num("expander_threshold_dbfs"), num("expander_ratio"), num("expander_max_attenuation_db"),
        num("expander_attack_ms"), num("expander_release_ms"));
    detector("expander", _exLow, _exHigh);

    if (is("agc_enabled") && !(_agcOn && wasOn))
        _agc = Agc();
    _agcOn = is("agc_enabled");
    _agc.set({ num("agc_target_lufs"), num("agc_loudness_window_ms"), num("agc_gain_increase_db_per_second"),
        num("agc_gain_decrease_db_per_second"), num("agc_max_gain_db"), num("agc_max_attenuation_db"),
        num("agc_activity_threshold_dbfs"), num("agc_activity_hysteresis_db"), num("agc_hold_ms"), num("agc_deadband_db") });

    turn(_deesserOn, is("deesser_enabled"), _deesser);
    _deesser.set(num("deesser_frequency_hz"), num("deesser_width_octaves"), num("deesser_threshold_dbfs"),
        num("deesser_ratio"), num("deesser_max_reduction_db"), num("deesser_attack_ms"), num("deesser_release_ms"));

    static const char* const BANDS[3] = { "_low", "_mid", "_high" };
    for (const std::string p : { "compressor", "limiter" }) {
        const bool rms = p == "compressor";
        Dynamics& d = rms ? _compressor : _limiter;
        const bool to = is(p + "_enabled"), three = c[p + "_bands"].get<int>() == 3;
        if (to && three && !(d.on && d.bands && wasOn))
            d.crossover.reset();
        d.on = to;
        d.bands = three;
        d.crossover.set(num(p + "_low_crossover_hz"), num(p + "_high_crossover_hz"));
        for (int i = 0; i < 3; i++) {
            const std::string k = p + BANDS[i];
            d.band[i].set(num(k + "_threshold_dbfs"), num(k + "_ratio"), num(k + "_knee_db"), 
                num(k + "_attack_ms"), num(k + "_release_ms"), rms);
            d.makeup[i] = rms ? dbToLin(num(k + "_makeup_gain_db")) : 1;
        }
        // (9 dB: the knee that the full band compressor always has)
        d.full.set(num(p + "_threshold_dbfs"), num(p + "_ratio"), rms ? linToDb(2.828427) : num(p + "_knee_db"),
            num(p + "_attack_ms"), num(p + "_release_ms"), rms);
        d.fullMakeup = rms ? dbToLin(num(p + "_makeup_gain_db")) : 1;
        d.filtered = rms;
        if (rms)
            detector(p, d.detectorLow, d.detectorHigh);
    }

    turn(_peakOn, is("lookahead_limiter_enabled"), _peak);
    _peak.set(num("lookahead_limiter_ceiling_dbfs"), num("lookahead_limiter_lookahead_ms"), 
        num("lookahead_limiter_release_ms"), is("lookahead_limiter_true_peak"));
}

/** 
 * A transmission starts. What the filters still have of the last one is dropped; the levels 
 * are what they would be after that much silence. The AGC's gain stays. 
 */
void AudioProcessing::Chain::start(uint32_t gapMs) {
    _low.reset();
    _high.reset();
    for (Biquad* f : { &_eqLow, &_eqMid, &_eqHigh, &_exLow, &_exHigh }) f->reset();
    _expander.gap(gapMs);
    _agc.gap(gapMs);
    _deesser.reset();
    _compressor.start(gapMs);
    _limiter.start(gapMs);
    _peak.reset();
    _inMeter.gap(gapMs);
    _outMeter.gap(gapMs);
    // (a short break is still the same one)
    if (gapMs > 1000) {
        _inMeter.startWhole();
        _outMeter.startWhole();
    }
}

void AudioProcessing::Chain::_bandPass(double* x, unsigned n) {
    if (_bandPassHigh) _high.process(x, n);
    if (_bandPassLow) _low.process(x, n);
}

void AudioProcessing::Chain::before(double* x, unsigned n) {
    for (unsigned i = 0; i < n; i++) {
        _inPeak = std::max(_inPeak, std::fabs(x[i]));
        _inMeter.add(x[i]);
        x[i] *= _inGain;
    }
    // (for the transmitter it is after the dynamics, for what those add)
    if (!_transmit)
        _bandPass(x, n);
}

void AudioProcessing::Chain::after(double* x, unsigned n) {

    for (int stage : _order) {
        if (stage == EQUALIZER && _eq) {
            _eqLow.process(x, n);
            _eqMid.process(x, n);
            _eqHigh.process(x, n);
        }
        else if (stage == EXPANDER && _expanderOn)
            for (unsigned i = 0; i < n; i++)
                x[i] *= _expander.gain(_exLow.process(_exHigh.process(x[i])));
        else if (stage == AGC && _agcOn)
            for (unsigned i = 0; i < n; i++)
                x[i] = _agc.process(x[i]);
        else if (stage == DEESSER && _deesserOn)
            for (unsigned i = 0; i < n; i++)
                x[i] = _deesser.process(x[i]);
        else if (stage == COMPRESSOR && _compressor.on)
            _compressor.process(x, n);
        else if (stage == LIMITER && _limiter.on)
            _limiter.process(x, n);
    }

    if (_transmit)
        _bandPass(x, n);
    for (unsigned i = 0; i < n; i++) {
        x[i] *= _outGain;
        if (_peakOn)
            x[i] = _peak.process(x[i]);
        _outPeak = std::max(_outPeak, std::fabs(x[i]));
        _outMeter.add(x[i]);
    }

    // Twice a second
    _samples += n;
    if (_samples >= 24000) {
        _samples = 0;
        _publish();
    }
}

void AudioProcessing::Chain::Dynamics::process(double* x, unsigned n) {
    if (!bands) {
        for (unsigned i = 0; i < n; i++) {
            const double d = filtered ? detectorLow.process(detectorHigh.process(x[i])) : x[i];
            x[i] *= full.gain(d) * fullMakeup;
        }
        return;
    }
    crossover.split(x, n);
    for (unsigned i = 0; i < n; i++) {
        const double l = crossover.low[i], m = crossover.mid[i], h = crossover.high[i];
        x[i] = l * band[0].gain(l) * makeup[0] + m * band[1].gain(m) * makeup[1] + h * band[2].gain(h) * makeup[2];
    }
}

void AudioProcessing::Chain::Dynamics::start(uint32_t gapMs) {
    crossover.reset();
    detectorLow.reset();
    detectorHigh.reset();
    full.gap(gapMs);
    for (Compressor& b : band) b.gap(gapMs);
}

/** The most that any band was turned down since the last time */
float AudioProcessing::Chain::Dynamics::takeDb() {
    double g = 1;
    for (Compressor* c : { &band[0], &band[1], &band[2], &full }) {
        g = std::min(g, c->lowest);
        c->lowest = 1;
    }
    return on ? (float)linToDb(g) : 0;
}

void AudioProcessing::Chain::_publish() {
    auto take = [](double& lowest, bool on) { 
        const double g = lowest; 
        lowest = 1; 
        return on ? (float)linToDb(g) : 0.0f;
    };
    _m.inPeak = (float)std::max(-96.0, linToDb(_inPeak));
    _m.outPeak = (float)std::max(-96.0, linToDb(_outPeak));
    _inPeak = _outPeak = 0;
    _m.inLufs = (float)_inMeter.whole();
    _m.outLufs = (float)_outMeter.whole();
    _m.agc = _agcOn ? (float)_agc.gainDb() : 0.0f;
    _m.expander = take(_expander.lowest, _expanderOn);
    _m.deesser = take(_deesser.lowest, _deesserOn);
    _m.compressor = _compressor.takeDb();
    _m.limiter = _limiter.takeDb();
    _m.peakLimiter = take(_peak.lowest, _peakOn);
    _m.count++;
}

json AudioProcessing::Chain::meters() const {
    auto r = [](const std::atomic<float>& v) { return std::round(v.load() * 10) / 10; };
    return { { "on", _m.on.load() }, { "count", _m.count.load() }, 
        { "inPeak", r(_m.inPeak) }, { "inLufs", r(_m.inLufs) }, 
        { "outPeak", r(_m.outPeak) }, { "outLufs", r(_m.outLufs) },
        { "agc", r(_m.agc) }, { "expander", r(_m.expander) }, { "deesser", r(_m.deesser) },
        { "compressor", r(_m.compressor) }, { "limiter", r(_m.limiter) }, { "peak", r(_m.peakLimiter) } };
}

    }
}
