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
#include <cstdio>
#include <string>
#include <vector>

#include "PCM16Frame.h"

namespace kc1fsz {

    namespace amp {

/**
 * Converts a stream of samples at any rate to 48K, a block at a time, with
 * a band-limited (windowed sinc) interpolator. Going down from a higher rate
 * the band is cut at a little under 24 kHz so nothing folds back; going up
 * it is cut a little under the source's Nyquist frequency so no images are
 * made. There's no delay: output sample n is at the time of input sample
 * n * inRate / 48000.
 */
class RateConverter48K {
public:

    explicit RateConverter48K(unsigned inRate = 48000);

    unsigned getInRate() const { return _inRate; }

    /**
     * Adds input samples (any number).
     */
    void push(const float* in, unsigned n);

    /**
     * Says that there is no more input, so the last output samples can be
     * made (the input past the end is taken as silence).
     */
    void finish() { _finished = true; }

    /**
     * Makes up to n output samples.
     * @returns How many were made. Fewer than n means that more input is
     *   needed (or that the end has been reached, after finish()).
     */
    unsigned pull(float* out, unsigned n);

    /** @returns True when finish() has been called and all output is out. */
    bool done() const;

    /** The number of output samples that a given number of input samples makes. */
    static uint64_t outputLength(uint64_t inSamples, unsigned inRate);

private:

    float _tap(double d) const;

    unsigned _inRate;
    // Output samples are at input time n * _inRate / 48000
    uint64_t _outIx = 0;
    // Input samples held, the first being input number _bufStart
    std::vector<float> _buf;
    uint64_t _bufStart = 0;
    uint64_t _inTotal = 0;
    bool _finished = false;
    // The filter, 2 * _halfWidth input samples wide
    double _fc;
    int _halfWidth;
    std::vector<float> _table;
};

/**
 * Reads a sound file a 20ms frame at a time, as 48K mono PCM, without
 * loading all of it (so long files are fine). Formats are picked by the
 * file's extension, as Asterisk does:
 *
 * - .wav: PCM (8, 16, 24 or 32-bit), 32/64-bit float, mu-law or A-law, any
 *   number of channels (mixed to mono), any sample rate.
 * - Raw 16-bit little-endian PCM (signed linear): .sln/.slin/.raw (8 kHz),
 *   .sln12, .sln16, .sln24, .sln32, .sln44, .sln48, .sln96, .sln192 (and the
 *   .slinNN spellings).
 * - Raw G.711: .ulaw/.ul/.mu/.pcm (mu-law), .alaw/.al (A-law), 8 kHz.
 *
 * Anything that isn't at 48 kHz is resampled (see RateConverter48K).
 */
class AudioFileReader {
public:

    AudioFileReader();
    ~AudioFileReader();
    AudioFileReader(const AudioFileReader&) = delete;
    AudioFileReader& operator=(const AudioFileReader&) = delete;

    /**
     * @param err Set to a description of the problem on failure.
     */
    bool open(const char* path, std::string& err);

    /**
     * Reads from memory. The data is copied. The name is only used to pick
     * the format by extension.
     */
    bool openMemory(const char* name, const uint8_t* data, size_t len, std::string& err);

    /**
     * Makes the next 20ms of audio. The last frame is padded with silence.
     * @returns false at the end (nothing put in out).
     */
    bool readFrame(int16_t* out48k);

    /** Frames that the whole file makes. */
    unsigned getFrameCount() const { return _frameCount; }
    unsigned getFramesRead() const { return _framesRead; }
    unsigned getRate() const { return _rate; }
    unsigned getChannels() const { return _channels; }
    /** ex: "WAV 16-bit 44100 Hz stereo" */
    const std::string& getDescription() const { return _description; }

    /**
     * @returns True if the name ends with a supported extension (any case).
     */
    static bool isSupportedName(const std::string& name);

    /**
     * Finds the file for a name, the way Asterisk's playback does: if the
     * name has an extension that is supported then that file is used,
     * otherwise each extension is tried in turn, the best quality first
     * (.sln48, .wav, .sln96, .sln192, .sln44, .sln32, .sln24, .sln16, .sln12,
     * .sln, .slin, .raw, .ulaw, .ul, .mu, .pcm, .alaw, .al).
     * @returns The path of the file, or empty (with err set) if none exists.
     */
    static std::string resolve(const std::string& name, std::string& err);

    /** The extensions, in the order that resolve() tries them. */
    static const std::vector<std::string>& extensions();

private:

    enum class Enc { PCM_U8, PCM16, PCM24, PCM32, FLOAT32, FLOAT64, ULAW, ALAW };

    bool _start(const std::string& name, std::string& err);
    bool _parseWav(std::string& err);
    size_t _read(uint8_t* buf, size_t n);
    bool _seek(uint64_t pos);
    float _sample(const uint8_t* p) const;
    void _fill();

    FILE* _file = nullptr;
    std::vector<uint8_t> _mem;
    bool _isMem = false;
    uint64_t _memPos = 0;

    Enc _enc = Enc::PCM16;
    unsigned _rate = 0;
    unsigned _channels = 1;
    unsigned _bytesPerSample = 2;
    // Bytes of audio not read yet
    uint64_t _dataLeft = 0;
    unsigned _frameCount = 0;
    unsigned _framesRead = 0;
    std::string _description;

    RateConverter48K _conv;
};

/**
 * Loads a short sound file (ex: an announcement) and converts it to 20ms
 * frames of 48K PCM, ready to go on a BridgeCall play queue. The last frame
 * is padded with silence. The formats are the ones that AudioFileReader
 * takes.
 *
 * @param maxSeconds Longer files are truncated (with a warning in err).
 * @param err Set to a description of the problem on failure, or of any
 *   warning on success.
 * @returns true if the file was loaded.
 */
bool loadAudioFile48K(const char* path, std::vector<PCM16Frame>& frames,
    std::string& err, unsigned maxSeconds = 60);

/**
 * Same as above for a file that has already been read into memory. The
 * name is only used to pick the format by extension.
 */
bool decodeAudioFile48K(const char* name, const uint8_t* data, size_t len,
    std::vector<PCM16Frame>& frames, std::string& err, unsigned maxSeconds = 60);

    }
}
