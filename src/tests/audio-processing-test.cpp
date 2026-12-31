/**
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
/*
 Tests of the audio processing (AudioProcessing, AudioDsp.h).
 */
#include <chrono>
#include <cmath>
#include <cstring>
#include <iostream>
#include <vector>

#include "AudioProcessing.h"
#include "EmphasisFilter.h"

using namespace std;
using namespace kc1fsz::amp;
using json = nlohmann::json;

extern unsigned char _amp_core_www_audio_presets_json[];
extern unsigned int _amp_core_www_audio_presets_json_len;

static int failures = 0;
#define CHECK(c) do { if (!(c)) { cout << "FAIL line " << __LINE__ << ": " #c << endl; failures++; } } while (0)

static const char* const STAGES[] = { "bandpass", "equalizer", "expander", "agc", "deesser", "compressor", 
    "limiter", "lookahead_limiter" };

/** A configuration with one chain on, and only the stages that settings turns on */
static json chain(const char* which, const json& settings) {
    json c = { { "enabled", true } };
    for (const char* s : STAGES)
        c[string(s) + "_enabled"] = false;
    c.update(settings);
    return { { "audio", { { which, c } } } };
}

/** Receives audio (1.0 is full scale) */
static vector<float> receive(AudioProcessing& a, vector<float> x, bool start = true) {
    for (float& v : x) v *= 32768;
    if (start)
        a.rxStart(60000);
    for (size_t i = 0; i + 960 <= x.size(); i += 960) {
        a.rxBefore(&x[i], 960);
        a.rxAfter(&x[i], 960);
    }
    for (float& v : x) v /= 32768;
    return x;
}

static double rmsDb(const vector<float>& x, size_t from, size_t to) {
    double sum = 0;
    for (size_t i = from; i < to; i++) sum += (double)x[i] * x[i];
    return 10 * log10(sum / (to - from) + 1e-12);
}

static vector<float> tone(double hz, double amp, double sec) {
    vector<float> x((size_t)(sec * 50) * 960);
    for (size_t i = 0; i < x.size(); i++) x[i] = amp * sin(2 * M_PI * hz * i / 48000);
    return x;
}

/** How much a tone is changed, in dB */
static double gainAt(AudioProcessing& a, double hz, double amp = 0.05) {
    const auto x = tone(hz, amp, 2);
    return rmsDb(receive(a, x), 48000, 96000) - rmsDb(x, 48000, 96000);
}

/** 
 * The level (dBFS) of the second half of each second, of what FFmpeg 7.1 makes of referenceSignal()
 * with the filters that USBRadioPlus uses, and what its own AGC makes of it.
 */
static const struct { const char* name; const char* section; const char* settings; double db[6]; } REFERENCE[] = {
    { "bandpass", "rx", R"({"bandpass_enabled": true, "bandpass_highpass_hz": 250, "bandpass_lowpass_hz": 3400})", { -44.561, -16.603, -58.541, -24.561, -120.000, -19.701 } },
    { "compressor1", "rx", R"({"compressor_enabled": true, "compressor_bands": 1, "compressor_threshold_dbfs": -30, "compressor_attack_ms": 20, "compressor_release_ms": 300})", { -41.613, -22.684, -55.592, -25.911, -120.000, -23.924 } },
    { "compressor3", "rx", R"({"compressor_enabled": true, "compressor_bands": 3, "compressor_low_threshold_dbfs": -24, "compressor_low_ratio": 2.5, "compressor_low_knee_db": 9, "compressor_low_attack_ms": 20, "compressor_low_release_ms": 300, "compressor_mid_threshold_dbfs": -24, "compressor_mid_ratio": 2.5, "compressor_mid_knee_db": 9, "compressor_mid_attack_ms": 20, "compressor_mid_release_ms": 300, "compressor_high_threshold_dbfs": -24, "compressor_high_ratio": 2.5, "compressor_high_knee_db": 9, "compressor_high_attack_ms": 20, "compressor_high_release_ms": 300})", { -41.613, -19.550, -55.592, -23.288, -120.000, -20.850 } },
    { "deemphasis", "radio", R"({"deemphasis_enabled": true})", { -37.388, -9.430, -51.368, -17.388, -120.000, -12.528 } },
    { "deesser", "rx", R"({"deesser_enabled": true, "deesser_threshold_dbfs": -40, "deesser_max_reduction_db": 8})", { -41.781, -15.185, -55.592, -23.144, -120.000, -18.283 } },
    { "equalizer", "rx", R"({"equalizer_enabled": true, "equalizer_low_gain_db": 4, "equalizer_mid_gain_db": -3, "equalizer_high_gain_db": 5})", { -38.684, -10.726, -52.664, -18.684, -120.000, -13.824 } },
    { "expander", "rx", R"({"expander_enabled": true, "expander_threshold_dbfs": -40})", { -42.260, -13.654, -55.592, -21.613, -120.000, -16.752 } },
    { "limiter1", "rx", R"({"limiter_enabled": true, "limiter_bands": 1, "limiter_threshold_dbfs": -20, "limiter_knee_db": 0})", { -41.613, -24.536, -55.592, -25.933, -120.000, -24.776 } },
    { "limiter3", "rx", R"({"limiter_enabled": true, "limiter_bands": 3, "limiter_low_threshold_dbfs": -20, "limiter_low_ratio": 10, "limiter_low_knee_db": 6, "limiter_low_attack_ms": 50, "limiter_low_release_ms": 300, "limiter_mid_threshold_dbfs": -20, "limiter_mid_ratio": 10, "limiter_mid_knee_db": 6, "limiter_mid_attack_ms": 10, "limiter_mid_release_ms": 100, "limiter_high_threshold_dbfs": -20, "limiter_high_ratio": 20, "limiter_high_knee_db": 6, "limiter_high_attack_ms": 1, "limiter_high_release_ms": 50})", { -41.613, -18.052, -55.592, -22.084, -120.000, -19.204 } },
    { "plhigh", "radio", R"({"pl_filter": 1, "pl_highpass_hz": 250})", { -42.834, -14.875, -56.813, -22.834, -120.000, -17.973 } },
    { "plnotch", "radio", R"({"pl_filter": 2, "pl_tone_hz": 100})", { -41.620, -13.661, -55.599, -21.620, -115.314, -16.759 } },
    { "agc", "rx", R"({"agc_enabled": true, "agc_max_gain_db": 12, "agc_max_attenuation_db": 12})", { -41.603, -17.112, -61.495, -27.049, -120.000, -24.494 } },
};

static vector<float> referenceSignal() {
    static const double LEVEL[6] = { 0.02, 0.5, 0.004, 0.2, 0.0, 0.35 };
    vector<float> x(6 * 48000);
    for (size_t i = 0; i < x.size(); i++) {
        const double t = i / 48000.0, w = 2 * M_PI * t;
        x[i] = LEVEL[i / 48000] * (0.5 * sin(180 * w) + 0.6 * sin(900 * w) + 0.4 * sin(2700 * w) + 
            0.5 * sin(4300 * w)) * (0.6 + 0.4 * sin(3 * w));
    }
    return x;
}

static void referenceTest() {
    const auto x = referenceSignal();
    for (const auto& r : REFERENCE) {
        AudioProcessing a(true);
        const json s = json::parse(r.settings);
        a.apply(strcmp(r.section, "radio") == 0 ? json{ { "audio", { { "radio", s } } } } : chain("rx", s));
        const auto y = receive(a, x);
        double worst = 0;
        for (int sec = 0; sec < 6; sec++)
            // (nothing much is left there: what the filters ring)
            if (r.db[sec] > -100)
                worst = max(worst, abs(rmsDb(y, sec * 48000 + 24000, sec * 48000 + 48000) - r.db[sec]));
        cout << r.name << ": at most " << worst << " dB from the reference" << endl;
        // (The AGC looks at the loudness every 100 ms. Where that and the end of its hold fall together,
        // one of the two starts to turn up 100 ms before the other.)
        CHECK(worst < (strcmp(r.name, "agc") == 0 ? 0.25 : 0.02));
    }
}

static void settingsTest() {
    // Nothing given: off, and where everything starts
    json c = AudioProcessing::complete("rx", json::object());
    CHECK(c["enabled"] == false && c["agc_target_lufs"] == -23 && c["compressor_bands"] == 3);
    CHECK(c["stage_order"] == "equalizer,expander,agc,deesser,compressor,limiter");
    // Out of the limits, strings, and what makes no sense
    c = AudioProcessing::complete("tx", { { "enabled", "yes" }, { "agc_target_lufs", 50 }, { "expander_ratio", "2.5" }, 
        { "agc_hold_ms", "nan" }, { "input_gain_db", "1e5" }, { "output_gain_db", nullptr }, { "compressor_bands", 2 }, 
        { "limiter_enabled", "off" }, { "bandpass_lowpass_hz", 5 }, { "limiter_low_crossover_hz", 2000 }, 
        { "limiter_high_crossover_hz", 200 }, { "stage_order", "limiter, AGC,agc,nothing" }, { "unknown", 1 } });
    CHECK(c["enabled"] == true && c["agc_target_lufs"] == -3 && c["expander_ratio"] == 2.5 && c["agc_hold_ms"] == 500);
    CHECK(c["input_gain_db"] == 0 && c["output_gain_db"] == 0 && c["compressor_bands"] == 1 && c["limiter_enabled"] == false);
    CHECK(c["bandpass_lowpass_hz"] == 1000 && c["limiter_high_crossover_hz"] == 2500 && !c.contains("unknown"));
    CHECK(c["stage_order"] == "limiter,agc,equalizer,expander,deesser,compressor");
    // What came out is taken as it is
    CHECK(AudioProcessing::complete("tx", c) == c);
    for (const json& bad : { json(), json(5), json("x"), json::array() })
        CHECK(AudioProcessing::complete("rx", bad)["enabled"] == false);
    AudioProcessing a(true);
    for (const json& bad : { json(), json{ { "audio", 5 } }, json{ { "audio", { { "rx", 7 }, { "tx", "x" } } } } }) {
        a.apply(bad);
        CHECK(!a.isRxOn() && !a.isTxOn());
    }

    // The presets that come with it: nothing misspelled, nothing out of the limits
    const json d = a.describe();
    CHECK(d["presets"].size() >= 3 && d["chain"].size() > 90 && d["radio"].size() == 9);
    CHECK(AudioProcessing(false).describe()["radio"].empty());
    for (const json& p : json::parse(_amp_core_www_audio_presets_json, 
        _amp_core_www_audio_presets_json + _amp_core_www_audio_presets_json_len)["presets"]) {
        const json all = AudioProcessing::complete("rx", p["settings"]);
        for (auto it = p["settings"].begin(); it != p["settings"].end(); ++it) {
            if (!all.contains(it.key()) || all[it.key()] != it.value()) {
                cout << "preset " << p["name"] << ": " << it.key() << endl;
                failures++;
            }
        }
        // Speech-like audio comes out at a sensible level
        a.apply(chain("rx", p["settings"]));
        const auto y = receive(a, referenceSignal());
        const double loud = rmsDb(y, 60000, 90000);
        float peak = 0;
        for (float v : y) peak = max(peak, abs(v));
        cout << "preset " << p["name"] << ": " << loud << " dBFS, peak " << 20 * log10(peak) << endl;
        CHECK(loud > -30 && loud < -6 && peak < 1);
    }
}

static void radioTest() {
    // Nothing is on: nothing is done
    AudioProcessing a(true);
    CHECK(!a.isRxOn() && !a.isTxOn());
    vector<int16_t> pcm(960);
    for (int i = 0; i < 960; i++) pcm[i] = i * 30 - 14000;
    auto same = pcm;
    a.outStart(); a.outProcess(pcm.data(), 960);
    CHECK(pcm == same && !a.rxForDtmf(pcm.data(), 960));

    // The PL filters work without a chain, and only take out the tone
    a.apply({ { "audio", { { "radio", { { "pl_filter", 2 }, { "pl_tone_hz", 127.3 } } } } } });
    CHECK(a.isRxOn() && !a.isTxOn());
    CHECK(gainAt(a, 127.3) < -60 && gainAt(a, 123.0) > -30 && abs(gainAt(a, 300)) < 0.1);
    a.apply({ { "audio", { { "radio", { { "pl_filter", 1 }, { "pl_highpass_hz", 270 } } } } } });
    CHECK(gainAt(a, 203.5) < -40 && gainAt(a, 100) < -80 && abs(gainAt(a, 400)) < 0.3);
    // Not on a PC
    AudioProcessing pc(false);
    pc.apply({ { "audio", { { "radio", { { "pl_filter", 1 }, { "deemphasis_enabled", true }, { "preemphasis_enabled", true } } } } } });
    CHECK(!pc.isRxOn());

    // De-emphasis: 6 dB an octave, 0 dB at 1 kHz
    a.apply({ { "audio", { { "radio", { { "deemphasis_enabled", true }, { "preemphasis_enabled", true } } } } } });
    CHECK(abs(gainAt(a, 1000)) < 0.01 && abs(gainAt(a, 2000) + 5.6) < 0.3 && abs(gainAt(a, 500) - 4.9) < 0.5);
    // Pre-emphasis is the opposite: both together change nothing (up to its low-pass)
    for (double hz : { 300.0, 1000.0, 3000.0 }) {
        const auto x = tone(hz, 0.1, 1);
        vector<int16_t> out(x.size());
        for (size_t i = 0; i < x.size(); i++) out[i] = lround(x[i] * 32768);
        a.outStart();
        for (size_t i = 0; i < out.size(); i += 960) a.outProcess(&out[i], 960);
        vector<float> y(out.begin(), out.end());
        for (float& v : y) v /= 32768;
        const double up = rmsDb(y, 24000, 48000) - rmsDb(x, 24000, 48000);
        const double both = rmsDb(receive(a, y), 24000, 48000) - rmsDb(x, 24000, 48000);
        cout << hz << " Hz: pre-emphasis " << up << " dB, with de-emphasis " << both << " dB" << endl;
        CHECK(abs(both) < 0.1);
    }
    // It can't make anything go around: a loud high tone stays under full scale
    a.outStart();
    int most = 0;
    for (int b = 0; b < 50; b++) {
        for (int i = 0; i < 960; i++) pcm[i] = 30000 * sin(2 * M_PI * 3000 * (b * 960 + i) / 48000);
        a.outProcess(pcm.data(), 960);
        for (int16_t v : pcm) most = max(most, abs((int)v));
    }
    CHECK(most > 28000 && most <= 32100);
}

static void dynamicsTest() {
    AudioProcessing a(true);
    // The AGC: loud and quiet come out alike, and a pause doesn't change its gain
    a.apply(chain("rx", { { "agc_enabled", true }, { "agc_target_lufs", -20 }, { "agc_max_gain_db", 20 }, 
        { "agc_max_attenuation_db", 20 }, { "agc_gain_increase_db_per_second", 10 }, { "agc_gain_decrease_db_per_second", 10 },
        { "agc_deadband_db", 0.5 } }));
    for (double amp : { 0.5, 0.03 }) {
        auto y = receive(a, tone(1000, amp, 6));
        const double level = rmsDb(y, y.size() - 48000, y.size());
        y = receive(a, vector<float>(48000 * 3), false);
        y = receive(a, tone(1000, amp, 0.2), false);
        const double after = rmsDb(y, 4800, y.size());
        cout << "AGC: " << 20 * log10(amp) << " dB comes out at " << level << ", after a pause " << after << endl;
        CHECK(abs(level + 20) < 1.2 && abs(after - level) < 0.3);
    }
    // Three bands without any reduction add up to the same loudness at all frequencies
    a.apply(chain("rx", { { "compressor_enabled", true }, { "compressor_low_threshold_dbfs", 0 }, 
        { "compressor_mid_threshold_dbfs", 0 }, { "compressor_high_threshold_dbfs", 0 } }));
    for (double hz : { 100.0, 500.0, 1000.0, 2000.0, 6000.0 })
        CHECK(abs(gainAt(a, hz)) < 0.05);
    // The de-esser leaves the rest alone
    a.apply(chain("rx", { { "deesser_enabled", true }, { "deesser_threshold_dbfs", -40 }, { "deesser_max_reduction_db", 12 }, { "deesser_ratio", 10 } }));
    CHECK(gainAt(a, 4000, 0.2) < -11 && gainAt(a, 500, 0.2) > -1);

    // The peak limiter: also what is between the samples (11.9 kHz near an eighth of a turn)
    for (bool between : { false, true }) {
        a.apply(chain("rx", { { "lookahead_limiter_enabled", true }, { "lookahead_limiter_ceiling_dbfs", -6 }, 
            { "lookahead_limiter_true_peak", between } }));
        vector<float> x(48000 * 2);
        for (size_t i = 0; i < x.size(); i++)
            x[i] = (i % 24000 < 12000 ? 0.05 : 0.95) * sin(2 * M_PI * 11990.0 * i / 48000 + M_PI / 4);
        const auto y = receive(a, x);
        // (finely, with a long filter)
        double sample = 0, real = 0;
        for (size_t i = 40000; i < 44000; i++) {
            sample = max(sample, (double)abs(y[i]));
            for (int p = 1; p < 8; p++) {
                double v = 0;
                for (int k = -60; k <= 60; k++) {
                    const double d = k - p / 8.0;
                    v += y[i + k] * sin(M_PI * d) / (M_PI * d) * (0.5 + 0.5 * cos(M_PI * d / 61));
                }
                real = max(real, abs(v));
            }
        }
        cout << "peak limiter (" << (between ? "true peak" : "samples") << "): " << 20 * log10(sample) << " dBFS, " 
            << 20 * log10(real) << " dBTP" << endl;
        CHECK(sample <= 0.50119);
        CHECK(between ? real < 0.515 : true);
        // What is quiet comes out as it was, only later
        size_t late = 0;
        for (size_t d = 200; d < 300 && !late; d++) {
            bool all = true;
            for (size_t i = 1000; i < 9000 && all; i++) all = abs(y[i + d] - x[i]) < 1e-6;
            if (all) late = d;
        }
        CHECK(late == (between ? 246 : 240));
    }

    // The order matters: gain before the limiter, or after it
    json s = { { "equalizer_enabled", true }, { "equalizer_low_gain_db", 0 }, { "equalizer_high_gain_db", 0 },
        { "equalizer_mid_gain_db", 12 }, { "limiter_enabled", true }, { "limiter_bands", 1 }, { "limiter_threshold_dbfs", -20 } };
    a.apply(chain("rx", s));
    const double before = gainAt(a, 1000, 0.09);
    s["stage_order"] = "limiter,equalizer";
    a.apply(chain("rx", s));
    const double after = gainAt(a, 1000, 0.09);
    CHECK(before < 4 && after > 10);
}

/** Settings can change while there is audio: no gap and no click */
static void changeTest() {
    AudioProcessing a(true);
    json s = { { "equalizer_enabled", true }, { "agc_enabled", true }, { "compressor_enabled", true }, { "lookahead_limiter_enabled", true } };
    a.apply(chain("tx", s));
    a.txStart(60000);
    vector<int16_t> all;
    for (int b = 0; b < 200; b++) {
        int16_t pcm[960];
        for (int i = 0; i < 960; i++) pcm[i] = 3000 * sin(2 * M_PI * 200 * (b * 960 + i) / 48000);
        if (b % 20 == 10) {
            s["compressor_low_ratio"] = 2 + b % 3;
            s["agc_target_lufs"] = -20 - b % 5;
            s["equalizer_high_gain_db"] = b % 4;
            a.apply(chain("tx", s));
        }
        a.txProcess(pcm, 960);
        all.insert(all.end(), pcm, pcm + 960);
    }
    int step = 0, quiet = 0;
    for (size_t i = 48000; i < all.size(); i++) {
        step = max(step, abs(all[i] - all[i - 1]));
        quiet = abs((int)all[i]) < 50 ? quiet + 1 : 0;
        CHECK(quiet < 50);
    }
    cout << "changes while it plays: the largest step is " << step << endl;
    CHECK(step < 500);
    CHECK(a.meters()["tx"]["on"] == true && a.meters()["tx"]["count"] == 8 && a.meters()["rx"]["on"] == false);
    CHECK(a.meters()["tx"]["inPeak"].get<double>() < -20 && a.meters()["tx"]["inPeak"].get<double>() > -21.5);
}

static void loadTest() {
    AudioProcessing a(true);
    json s;
    for (const char* n : STAGES) s[string(n) + "_enabled"] = true;
    for (const char* b : { "_low", "_mid", "_high" })
        for (const char* p : { "compressor", "limiter" }) s[string(p) + b + "_threshold_dbfs"] = -50;
    json c = chain("rx", s);
    c["audio"]["radio"] = { { "deemphasis_enabled", true }, { "pl_filter", 2 } };
    a.apply(c);
    const auto x = referenceSignal();
    const auto t = chrono::steady_clock::now();
    receive(a, x);
    const double sec = chrono::duration<double>(chrono::steady_clock::now() - t).count();
    cout << "everything on, one chain: " << 100 * sec / 6 << "% of a processor" << endl;
    CHECK(sec < 3);
}

/** The hub's correction of a node (EmphasisFilter) is the same as the radio's emphasis here */
static void hubEmphasis() {
    for (const bool pre : { false, true }) {
        AudioProcessing a(true);
        a.apply({ { "audio", { { "radio", { { pre ? "preemphasis_enabled" : "deemphasis_enabled", true } } } } } });
        a.rxStart(60000);
        a.outStart();
        EmphasisFilter f(pre ? EmphasisKind::PREEMPH : EmphasisKind::DEEMPH);
        vector<int16_t> x(960 * 50), y;
        srand(1);
        for (size_t i = 0; i < x.size(); i++) 
            x[i] = (int16_t)(1500 * sin(2 * M_PI * 700 * i / 48000) + rand() % 1000 - 500);
        y = x;
        int worst = 0;
        for (size_t i = 0; i < x.size(); i += 960) {
            if (pre)
                a.outProcess(&x[i], 960);
            else {
                float r[960];
                copy(&x[i], &x[i] + 960, r);
                a.rxBefore(r, 960);
                for (unsigned k = 0; k < 960; k++) x[i + k] = (int16_t)lround(r[k]);
            }
            f.process(&y[i], 960);
        }
        // (de-emphasis has a limiter only in the hub: 1 ms later)
        const size_t late = pre ? 0 : EmphasisFilter::LATENCY_SAMPLES;
        for (size_t i = 0; i + late < x.size(); i++) worst = max(worst, abs(x[i] - y[i + late]));
        cout << (pre ? "pre" : "de") << "-emphasis for the hub: " << worst << " off at most" << endl;
        CHECK(worst <= 1);

        // Full scale at the end that gets louder: it is held down, not cut off
        f.reset();
        const double hz = pre ? 3000 : 200;
        double sum = 0, at = 0, off = 0;
        for (unsigned i = 0; i < 100; i++) {
            int16_t b[960];
            for (unsigned k = 0; k < 960; k++) b[k] = (int16_t)(32000 * sin(2 * M_PI * hz * (i * 960 + k) / 48000));
            f.process(b, 960);
            if (i >= 50)
                for (unsigned k = 0; k < 960; k++) {
                    const double w = 2 * M_PI * hz * ((i % 50) * 960 + k) / 48000;
                    sum += (double)b[k] * b[k]; at += b[k] * sin(w); off += b[k] * cos(w);
                }
        }
        const double n = 48000, tonePower = 2 * (at * at + off * off) / n / n, rest = sum / n - tonePower;
        const double thd = 10 * log10(rest / tonePower);
        cout << "    full scale at " << hz << " Hz: distortion " << thd << " dB" << endl;
        CHECK(thd < -30);
    }
}

int main(int, const char**) {
    hubEmphasis();
    settingsTest();
    referenceTest();
    radioTest();
    dynamicsTest();
    changeTest();
    loadTest();
    cout << (failures ? "FAILED" : "Audio processing tests passed") << endl;
    return failures ? 1 : 0;
}
