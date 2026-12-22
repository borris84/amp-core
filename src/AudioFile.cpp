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
#include <sys/stat.h>

#include <algorithm>
#include <cmath>
#include <cstring>

#include "itu-g711-codec/codec.h"

#include "amp/Ampersand.h"
#include "AudioFile.h"

using namespace std;

namespace kc1fsz {

    namespace amp {

// ----- RateConverter48K ------------------------------------------------------

static const unsigned OUT_RATE = 48000;
// Zero crossings of the sinc on each side. With the Kaiser window below this
// is about 80 dB down by the time the band edge is reached.
static const int ZERO_CROSSINGS = 48;
// The cut-off is this fraction of the lower of the two Nyquist frequencies
static const double ROLLOFF = 0.95;
static const double KAISER_BETA = 8.6;
// Table points per zero crossing (linear interpolation between them)
static const int TABLE_RES = 256;

static double besselI0(double x) {
    double sum = 1, term = 1;
    for (int k = 1; k < 50; k++) {
        term *= (x / (2 * k)) * (x / (2 * k));
        sum += term;
        if (term < sum * 1e-12)
            break;
    }
    return sum;
}

RateConverter48K::RateConverter48K(unsigned inRate)
:   _inRate(inRate ? inRate : OUT_RATE) {
    // In cycles per input sample
    const double scale = std::min(1.0, (double)OUT_RATE / _inRate);
    _fc = 0.5 * scale * ROLLOFF;
    _halfWidth = (_inRate == OUT_RATE) ? 0 : (int)ceil(ZERO_CROSSINGS / (2.0 * _fc));
    if (_halfWidth) {
        // h(u) with u in zero crossings: 2fc * sinc(u) * kaiser(u / Nz)
        _table.resize(ZERO_CROSSINGS * TABLE_RES + 2, 0);
        const double i0b = besselI0(KAISER_BETA);
        for (int i = 0; i <= ZERO_CROSSINGS * TABLE_RES; i++) {
            const double u = (double)i / TABLE_RES;
            const double sinc = (i == 0) ? 1.0 : sin(M_PI * u) / (M_PI * u);
            const double r = u / ZERO_CROSSINGS;
            const double win = besselI0(KAISER_BETA * sqrt(std::max(0.0, 1.0 - r * r))) / i0b;
            _table[i] = (float)(2.0 * _fc * sinc * win);
        }
    }
}

uint64_t RateConverter48K::outputLength(uint64_t inSamples, unsigned inRate) {
    if (inRate == 0)
        return inSamples;
    return (inSamples * OUT_RATE + inRate - 1) / inRate;
}

float RateConverter48K::_tap(double d) const {
    const double u = fabs(d) * 2.0 * _fc * TABLE_RES;
    const int i = (int)u;
    if (i >= ZERO_CROSSINGS * TABLE_RES)
        return 0;
    const float f = (float)(u - i);
    return _table[i] + f * (_table[i + 1] - _table[i]);
}

void RateConverter48K::push(const float* in, unsigned n) {
    _buf.insert(_buf.end(), in, in + n);
    _inTotal += n;
}

bool RateConverter48K::done() const {
    return _finished && _outIx >= outputLength(_inTotal, _inRate);
}

unsigned RateConverter48K::pull(float* out, unsigned n) {
    const uint64_t endOut = outputLength(_inTotal, _inRate);
    unsigned made = 0;
    while (made < n) {
        if (_finished && _outIx >= endOut)
            break;
        // The time of this output sample, in input samples: i0 + frac
        const uint64_t num = _outIx * _inRate;
        const uint64_t i0 = num / OUT_RATE;
        const double frac = (double)(num % OUT_RATE) / OUT_RATE;
        // The input needed reaches to i0 + _halfWidth
        if (!_finished && i0 + _halfWidth >= _inTotal)
            break;
        float y;
        if (_halfWidth == 0) {
            y = (i0 < _inTotal) ? _buf[i0 - _bufStart] : 0;
        } else {
            double acc = 0;
            const int64_t kFirst = (int64_t)i0 - _halfWidth + 1;
            const int64_t kLast = (int64_t)i0 + _halfWidth;
            for (int64_t k = kFirst; k <= kLast; k++) {
                // Before the start and after the end are silence
                if (k < 0 || (uint64_t)k >= _inTotal)
                    continue;
                const double d = (double)((int64_t)i0 - k) + frac;
                acc += _buf[k - _bufStart] * _tap(d);
            }
            y = (float)acc;
        }
        out[made++] = y;
        _outIx++;
    }
    // Let go of input that won't be needed again
    const uint64_t need = (_outIx * _inRate) / OUT_RATE;
    const uint64_t keepFrom = need > (uint64_t)_halfWidth ? need - _halfWidth : 0;
    if (keepFrom > _bufStart + 4096) {
        const uint64_t drop = std::min<uint64_t>(keepFrom - _bufStart, _buf.size());
        _buf.erase(_buf.begin(), _buf.begin() + drop);
        _bufStart += drop;
    }
    return made;
}

// ----- AudioFileReader -------------------------------------------------------

namespace {

struct RawType { const char* ext; unsigned rate; bool ulaw; bool alaw; };

// Asterisk's names for raw files (format_sln.c, format_pcm.c)
const RawType RAW_TYPES[] = {
    { ".sln48", 48000, false, false }, { ".slin48", 48000, false, false },
    { ".sln96", 96000, false, false }, { ".slin96", 96000, false, false },
    { ".sln192", 192000, false, false }, { ".slin192", 192000, false, false },
    { ".sln44", 44100, false, false }, { ".slin44", 44100, false, false },
    { ".sln32", 32000, false, false }, { ".slin32", 32000, false, false },
    { ".sln24", 24000, false, false }, { ".slin24", 24000, false, false },
    { ".sln16", 16000, false, false }, { ".slin16", 16000, false, false },
    { ".sln12", 12000, false, false }, { ".slin12", 12000, false, false },
    { ".sln", 8000, false, false }, { ".slin", 8000, false, false }, { ".raw", 8000, false, false },
    { ".ulaw", 8000, true, false }, { ".ul", 8000, true, false }, { ".mu", 8000, true, false },
    { ".pcm", 8000, true, false },
    { ".alaw", 8000, false, true }, { ".al", 8000, false, true },
};

bool endsWith(const string& s, const char* suffix) {
    const size_t n = strlen(suffix);
    if (s.size() < n)
        return false;
    for (size_t i = 0; i < n; i++)
        if (tolower((unsigned char)s[s.size() - n + i]) != suffix[i])
            return false;
    return true;
}

const RawType* rawType(const string& name) {
    for (const auto& t : RAW_TYPES)
        if (endsWith(name, t.ext))
            return &t;
    return nullptr;
}

uint16_t le16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }
uint32_t le32(const uint8_t* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

int16_t decodeAlaw(uint8_t a) {
    a ^= 0x55;
    int t = (a & 0x0f) << 4;
    const int seg = (a & 0x70) >> 4;
    if (seg == 0) t += 8;
    else if (seg == 1) t += 0x108;
    else { t += 0x108; t <<= seg - 1; }
    return (int16_t)((a & 0x80) ? t : -t);
}

bool fileExists(const string& path) {
    struct stat st;
    return stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode);
}

}

const vector<string>& AudioFileReader::extensions() {
    static const vector<string> exts = {
        ".sln48", ".wav", ".sln96", ".sln192", ".sln44", ".sln32", ".sln24",
        ".sln16", ".sln12", ".sln", ".slin", ".raw", ".ulaw", ".ul", ".mu", ".pcm",
        ".alaw", ".al"
    };
    return exts;
}

bool AudioFileReader::isSupportedName(const string& name) {
    return endsWith(name, ".wav") || rawType(name) != nullptr;
}

string AudioFileReader::resolve(const string& name, string& err) {
    err.clear();
    if (name.empty()) {
        err = "No file name";
        return "";
    }
    if (isSupportedName(name) && fileExists(name))
        return name;
    for (const auto& ext : extensions()) {
        if (fileExists(name + ext))
            return name + ext;
    }
    if (isSupportedName(name))
        err = "No such file " + name;
    else if (fileExists(name))
        err = "Unsupported file type " + name +
            " (use .wav, .sln48, .sln16, .sln, .ulaw or the other .slnNN rates)";
    else
        err = "No sound file " + name + ".* (looked for .sln48, .wav, .sln16, .sln, .ulaw and the others)";
    return "";
}

AudioFileReader::AudioFileReader() {
}

AudioFileReader::~AudioFileReader() {
    if (_file)
        fclose(_file);
}

size_t AudioFileReader::_read(uint8_t* buf, size_t n) {
    if (_isMem) {
        const size_t left = _mem.size() - (size_t)_memPos;
        const size_t k = std::min(n, left);
        memcpy(buf, _mem.data() + _memPos, k);
        _memPos += k;
        return k;
    }
    return _file ? fread(buf, 1, n, _file) : 0;
}

bool AudioFileReader::_seek(uint64_t pos) {
    if (_isMem) {
        if (pos > _mem.size())
            return false;
        _memPos = pos;
        return true;
    }
    return _file && fseeko(_file, (off_t)pos, SEEK_SET) == 0;
}

bool AudioFileReader::open(const char* path, string& err) {
    err.clear();
    _file = fopen(path ? path : "", "rb");
    if (!_file) {
        err = string("Unable to open ") + (path ? path : "");
        return false;
    }
    return _start(path, err);
}

bool AudioFileReader::openMemory(const char* name, const uint8_t* data, size_t len,
    string& err) {
    err.clear();
    _isMem = true;
    _mem.assign(data, data + len);
    return _start(name ? name : "", err);
}

bool AudioFileReader::_start(const string& name, string& err) {

    // How long the file is, to check the data length that it claims
    uint64_t size = 0;
    if (_isMem)
        size = _mem.size();
    else {
        struct stat st;
        if (fstat(fileno(_file), &st) == 0)
            size = (uint64_t)st.st_size;
    }

    if (endsWith(name, ".wav")) {
        if (!_parseWav(err))
            return false;
        // _parseWav leaves us at the start of the data
        uint64_t pos = _isMem ? _memPos : (uint64_t)ftello(_file);
        if (_dataLeft > size - std::min(size, pos))
            // Tolerate a data chunk that claims more than the file holds
            _dataLeft = size - std::min(size, pos);
    }
    else if (const RawType* t = rawType(name)) {
        _rate = t->rate;
        _channels = 1;
        _enc = t->ulaw ? Enc::ULAW : t->alaw ? Enc::ALAW : Enc::PCM16;
        _bytesPerSample = (_enc == Enc::PCM16) ? 2 : 1;
        _dataLeft = size;
        _description = string(t->ulaw ? "mu-law" : t->alaw ? "A-law" : "signed linear") +
            " " + to_string(_rate) + " Hz";
    }
    else {
        err = "Unsupported file type (use .wav, .sln48, .sln16, .sln, .ulaw or another .slnNN rate)";
        return false;
    }

    const uint64_t blockAlign = (uint64_t)_bytesPerSample * _channels;
    _dataLeft -= _dataLeft % blockAlign;
    const uint64_t samples = _dataLeft / blockAlign;
    if (samples == 0) {
        err = "No audio in file";
        return false;
    }
    const uint64_t out = RateConverter48K::outputLength(samples, _rate);
    _frameCount = (unsigned)((out + BLOCK_SIZE_48K - 1) / BLOCK_SIZE_48K);
    _conv = RateConverter48K(_rate);
    return true;
}

bool AudioFileReader::_parseWav(string& err) {
    uint8_t h[12];
    if (_read(h, 12) != 12 || memcmp(h, "RIFF", 4) != 0 || memcmp(h + 8, "WAVE", 4) != 0) {
        err = "Not a RIFF/WAVE file";
        return false;
    }
    uint64_t pos = 12;
    bool haveFmt = false;
    unsigned format = 0, bits = 0;
    while (true) {
        uint8_t ch[8];
        if (_read(ch, 8) != 8)
            break;
        const uint32_t len = le32(ch + 4);
        const uint64_t body = pos + 8;
        if (memcmp(ch, "fmt ", 4) == 0) {
            uint8_t f[40] = { 0 };
            const size_t want = std::min<uint32_t>(len, sizeof(f));
            if (len < 16 || _read(f, want) != want) {
                err = "Bad WAV fmt chunk";
                return false;
            }
            format = le16(f);
            _channels = le16(f + 2);
            _rate = le32(f + 4);
            bits = le16(f + 14);
            // WAVE_FORMAT_EXTENSIBLE: the real format is in the sub-format GUID
            if (format == 0xfffe && len >= 26)
                format = le16(f + 24);
            haveFmt = true;
        }
        else if (memcmp(ch, "data", 4) == 0) {
            if (!haveFmt) {
                err = "WAV data before fmt chunk";
                return false;
            }
            if (_channels < 1 || _channels > 32) {
                err = "Unsupported channel count " + to_string(_channels);
                return false;
            }
            if (_rate < 1000 || _rate > 384000) {
                err = "Unsupported sample rate " + to_string(_rate);
                return false;
            }
            string encName;
            if (format == 1 && bits == 8) { _enc = Enc::PCM_U8; encName = "8-bit"; }
            else if (format == 1 && bits == 16) { _enc = Enc::PCM16; encName = "16-bit"; }
            else if (format == 1 && bits == 24) { _enc = Enc::PCM24; encName = "24-bit"; }
            else if (format == 1 && bits == 32) { _enc = Enc::PCM32; encName = "32-bit"; }
            else if (format == 3 && bits == 32) { _enc = Enc::FLOAT32; encName = "32-bit float"; }
            else if (format == 3 && bits == 64) { _enc = Enc::FLOAT64; encName = "64-bit float"; }
            else if (format == 7 && bits == 8) { _enc = Enc::ULAW; encName = "mu-law"; }
            else if (format == 6 && bits == 8) { _enc = Enc::ALAW; encName = "A-law"; }
            else {
                err = "Unsupported WAV encoding (format " + to_string(format) + ", " +
                    to_string(bits) + " bits)" + (format == 0x31 ? ", GSM isn't supported" : "") +
                    "; use PCM, float, mu-law or A-law";
                return false;
            }
            _bytesPerSample = bits / 8;
            _dataLeft = len;
            _description = "WAV " + encName + " " + to_string(_rate) + " Hz " +
                (_channels == 1 ? string("mono") : _channels == 2 ? string("stereo") :
                to_string(_channels) + " channels");
            return true;
        }
        // Chunks are padded to an even length
        pos = body + len + (len & 1);
        if (!_seek(pos))
            break;
    }
    err = "No WAV data chunk";
    return false;
}

float AudioFileReader::_sample(const uint8_t* p) const {
    switch (_enc) {
    case Enc::PCM_U8: return (float)(((int)p[0] - 128) << 8);
    case Enc::PCM16: return (float)(int16_t)le16(p);
    case Enc::PCM24: {
        int32_t v = (int32_t)((uint32_t)p[0] << 8 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 24);
        return (float)(v >> 8) / 256.0f;
    }
    case Enc::PCM32: return (float)((double)(int32_t)le32(p) / 65536.0);
    case Enc::FLOAT32: {
        uint32_t u = le32(p);
        float f;
        memcpy(&f, &u, 4);
        return std::isfinite(f) ? f * 32768.0f : 0.0f;
    }
    case Enc::FLOAT64: {
        uint64_t u = (uint64_t)le32(p) | ((uint64_t)le32(p + 4) << 32);
        double d;
        memcpy(&d, &u, 8);
        return std::isfinite(d) ? (float)(d * 32768.0) : 0.0f;
    }
    case Enc::ULAW: return (float)decode_ulaw(p[0]);
    case Enc::ALAW: return (float)decodeAlaw(p[0]);
    }
    return 0;
}

void AudioFileReader::_fill() {
    if (_dataLeft == 0) {
        _conv.finish();
        return;
    }
    const unsigned blockAlign = _bytesPerSample * _channels;
    // About 20ms at the file's rate (at least a few samples)
    const unsigned want = std::max(16u, _rate / 50);
    uint8_t raw[4096];
    const unsigned maxSamples = std::min<uint64_t>(std::min<uint64_t>(want, sizeof(raw) / blockAlign),
        _dataLeft / blockAlign);
    const size_t got = _read(raw, (size_t)maxSamples * blockAlign);
    const unsigned samples = (unsigned)(got / blockAlign);
    if (samples == 0) {
        // The file is shorter than it said
        _dataLeft = 0;
        _conv.finish();
        return;
    }
    _dataLeft -= (uint64_t)samples * blockAlign;
    float mono[4096];
    for (unsigned i = 0; i < samples; i++) {
        float acc = 0;
        for (unsigned c = 0; c < _channels; c++)
            acc += _sample(raw + (i * _channels + c) * _bytesPerSample);
        mono[i] = acc / _channels;
    }
    _conv.push(mono, samples);
    if (_dataLeft == 0)
        _conv.finish();
}

bool AudioFileReader::readFrame(int16_t* out) {
    if (_rate == 0 || _framesRead >= _frameCount)
        return false;
    float f[BLOCK_SIZE_48K];
    unsigned have = 0;
    while (have < BLOCK_SIZE_48K) {
        have += _conv.pull(f + have, BLOCK_SIZE_48K - have);
        if (have == BLOCK_SIZE_48K || _conv.done())
            break;
        _fill();
    }
    if (have == 0)
        return false;
    for (unsigned i = 0; i < BLOCK_SIZE_48K; i++) {
        const float v = (i < have) ? f[i] : 0.0f;
        out[i] = (int16_t)lrintf(std::max(-32768.0f, std::min(32767.0f, v)));
    }
    _framesRead++;
    return true;
}

// ----- Whole file ------------------------------------------------------------

static bool readAll(AudioFileReader& r, vector<PCM16Frame>& frames, string& err,
    unsigned maxSeconds) {
    frames.clear();
    const unsigned maxFrames = maxSeconds * 50;
    int16_t pcm[BLOCK_SIZE_48K];
    while (r.readFrame(pcm)) {
        if (frames.size() >= maxFrames) {
            err = "Truncated to " + to_string(maxSeconds) + " seconds";
            break;
        }
        frames.push_back(PCM16Frame(pcm, BLOCK_SIZE_48K));
    }
    if (frames.empty()) {
        err = "No audio in file";
        return false;
    }
    return true;
}

bool decodeAudioFile48K(const char* name, const uint8_t* data, size_t len,
    vector<PCM16Frame>& frames, string& err, unsigned maxSeconds) {
    AudioFileReader r;
    if (!r.openMemory(name, data, len, err))
        return false;
    return readAll(r, frames, err, maxSeconds);
}

bool loadAudioFile48K(const char* path, vector<PCM16Frame>& frames, string& err,
    unsigned maxSeconds) {
    AudioFileReader r;
    if (!r.open(path, err))
        return false;
    return readAll(r, frames, err, maxSeconds);
}

    }
}
