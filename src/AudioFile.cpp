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
#include <cstring>
#include <fstream>
#include <iterator>
#include <algorithm>

#include "itu-g711-codec/codec.h"

#include "amp/Ampersand.h"
#include "amp/Resampler.h"
#include "AudioFile.h"

using namespace std;

namespace kc1fsz {

    namespace amp {

enum class SampleFormat { PCM16LE, ULAW };

static uint16_t le16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t le32(const uint8_t* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static bool endsWith(const string& s, const char* suffix) {
    const size_t n = strlen(suffix);
    if (s.size() < n)
        return false;
    for (size_t i = 0; i < n; i++)
        if (tolower((unsigned char)s[s.size() - n + i]) != suffix[i])
            return false;
    return true;
}

/**
 * Converts interleaved samples at 8/16/48K into 48K frames.
 */
static bool toFrames48K(const uint8_t* data, size_t len, SampleFormat fmt,
    unsigned channels, unsigned rate, vector<PCM16Frame>& frames, string& err,
    unsigned maxSeconds) {

    if (rate != 8000 && rate != 16000 && rate != 48000) {
        err = "Unsupported sample rate " + to_string(rate) + " (8000, 16000 or 48000)";
        return false;
    }
    if (channels < 1 || channels > 2) {
        err = "Unsupported channel count " + to_string(channels);
        return false;
    }
    const unsigned bytesPerSample = (fmt == SampleFormat::PCM16LE) ? 2 : 1;
    size_t samples = len / (bytesPerSample * channels);
    if (samples == 0) {
        err = "No audio in file";
        return false;
    }
    const size_t maxSamples = (size_t)rate * maxSeconds;
    if (samples > maxSamples) {
        err = "Truncated to " + to_string(maxSeconds) + " seconds";
        samples = maxSamples;
    }

    // Decode to mono 16-bit at the file rate
    vector<int16_t> pcm(samples);
    for (size_t i = 0; i < samples; i++) {
        int32_t acc = 0;
        for (unsigned c = 0; c < channels; c++) {
            const uint8_t* p = data + (i * channels + c) * bytesPerSample;
            acc += (fmt == SampleFormat::PCM16LE) ? (int16_t)le16(p) : decode_ulaw(*p);
        }
        pcm[i] = (int16_t)(acc / (int32_t)channels);
    }

    // 20ms blocks at the file rate, resampled to 48K
    const unsigned blockIn = rate / 50;
    Resampler resampler;
    resampler.setRates(rate, 48000);
    frames.clear();
    for (size_t start = 0; start < samples; start += blockIn) {
        int16_t in[BLOCK_SIZE_48K] = { 0 };
        const size_t n = std::min((size_t)blockIn, samples - start);
        memcpy(in, pcm.data() + start, n * sizeof(int16_t));
        int16_t out[BLOCK_SIZE_48K];
        resampler.resample(in, blockIn, out, BLOCK_SIZE_48K);
        frames.push_back(PCM16Frame(out, BLOCK_SIZE_48K));
    }
    return true;
}

static bool decodeWav(const uint8_t* d, size_t len, vector<PCM16Frame>& frames,
    string& err, unsigned maxSeconds) {

    if (len < 12 || memcmp(d, "RIFF", 4) != 0 || memcmp(d + 8, "WAVE", 4) != 0) {
        err = "Not a RIFF/WAVE file";
        return false;
    }
    bool haveFmt = false;
    unsigned audioFormat = 0, channels = 0, rate = 0, bits = 0;
    size_t pos = 12;
    while (pos + 8 <= len) {
        const uint8_t* chunk = d + pos;
        size_t chunkLen = le32(chunk + 4);
        const size_t bodyPos = pos + 8;
        if (chunkLen > len - bodyPos)
            // Tolerate a data chunk that claims more than the file holds
            chunkLen = len - bodyPos;
        if (memcmp(chunk, "fmt ", 4) == 0 && chunkLen >= 16) {
            audioFormat = le16(d + bodyPos);
            channels = le16(d + bodyPos + 2);
            rate = le32(d + bodyPos + 4);
            bits = le16(d + bodyPos + 14);
            // WAVE_FORMAT_EXTENSIBLE: the real format is in the sub-format GUID
            if (audioFormat == 0xfffe && chunkLen >= 26)
                audioFormat = le16(d + bodyPos + 24);
            haveFmt = true;
        }
        else if (memcmp(chunk, "data", 4) == 0) {
            if (!haveFmt) {
                err = "WAV data before fmt chunk";
                return false;
            }
            SampleFormat fmt;
            if (audioFormat == 1 && bits == 16)
                fmt = SampleFormat::PCM16LE;
            else if (audioFormat == 7 && bits == 8)
                fmt = SampleFormat::ULAW;
            else {
                err = "Unsupported WAV encoding (format " + to_string(audioFormat) +
                    ", " + to_string(bits) + " bits); use 16-bit PCM or mu-law";
                return false;
            }
            return toFrames48K(d + bodyPos, chunkLen, fmt, channels, rate, frames,
                err, maxSeconds);
        }
        // Chunks are padded to an even length
        pos = bodyPos + chunkLen + (chunkLen & 1);
    }
    err = "No WAV data chunk";
    return false;
}

bool decodeAudioFile48K(const char* name, const uint8_t* data, size_t len,
    vector<PCM16Frame>& frames, string& err, unsigned maxSeconds) {
    err.clear();
    const string n(name ? name : "");
    if (endsWith(n, ".wav"))
        return decodeWav(data, len, frames, err, maxSeconds);
    if (endsWith(n, ".ulaw") || endsWith(n, ".ul"))
        return toFrames48K(data, len, SampleFormat::ULAW, 1, 8000, frames, err, maxSeconds);
    if (endsWith(n, ".sln48"))
        return toFrames48K(data, len, SampleFormat::PCM16LE, 1, 48000, frames, err, maxSeconds);
    if (endsWith(n, ".sln16"))
        return toFrames48K(data, len, SampleFormat::PCM16LE, 1, 16000, frames, err, maxSeconds);
    if (endsWith(n, ".sln") || endsWith(n, ".raw"))
        return toFrames48K(data, len, SampleFormat::PCM16LE, 1, 8000, frames, err, maxSeconds);
    err = "Unsupported file type (use .wav, .ulaw, .ul, .sln, .sln16, .sln48 or .raw)";
    return false;
}

bool loadAudioFile48K(const char* path, vector<PCM16Frame>& frames, string& err,
    unsigned maxSeconds) {
    ifstream f(path, ios::binary);
    if (!f) {
        err = string("Unable to open ") + (path ? path : "");
        return false;
    }
    vector<uint8_t> data((istreambuf_iterator<char>(f)), istreambuf_iterator<char>());
    return decodeAudioFile48K(path, data.data(), data.size(), frames, err, maxSeconds);
}

    }
}
