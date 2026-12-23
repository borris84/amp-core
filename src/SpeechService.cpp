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
#include <fcntl.h>
#include <poll.h>
#include <sched.h>
#include <signal.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <map>
#include <numeric>
#include <regex>

#include "kc1fsz-tools/Log.h"

#include "amp/Ampersand.h"

#include "Loudness.h"
#include "SpeechService.h"
#include "TTSCancel.h"
#include "ThreadUtil.h"

using namespace std;
using json = nlohmann::json;

namespace kc1fsz {
    namespace amp {

// The longest that a piece of speech may take to make
static const unsigned TIMEOUT_MS = 15000;
// A radio that is keyed by the speech has this long to come up
static const unsigned LEAD_MS = 300;
static const size_t MAX_TEXT = 1000, MAX_QUEUED = 10;
static const double TARGET_LUFS = -23.0;

typedef vector<pair<string, string>> Choices;

struct Engine {
    const char* id;
    const char* name;
    Choices accents, voices;
    // Where its speed and pitch start
    int rate = 220, pitch = 50;
};

static const vector<Engine>& engineList() {
    static const vector<Engine> list = {
        { "espeak", "eSpeak NG", 
            { { "en-gb", "British" }, { "en-gb-x-rp", "British, Received Pronunciation" }, 
              { "en-gb-scotland", "Scottish" }, { "en-gb-x-gbclan", "Lancaster" }, 
              { "en-gb-x-gbcwmd", "West Midlands" }, { "en-029", "Caribbean" }, { "en-us", "American" } },
            { { "", "Standard" }, { "m1", "Male 1" }, { "m2", "Male 2" }, { "m3", "Male 3" }, { "m4", "Male 4" }, 
              { "m5", "Male 5" }, { "m6", "Male 6" }, { "m7", "Male 7" }, { "f1", "Female 1" }, 
              { "f2", "Female 2" }, { "f3", "Female 3" }, { "f4", "Female 4" }, { "f5", "Female 5" }, 
              { "croak", "Croak" }, { "whisper", "Whisper" } } },
        { "tgsb", "TGSpeechBox", 
            { { "en-gb", "British" }, { "en-us", "American" }, { "en-au", "Australian" }, { "en-ca", "Canadian" } },
            { { "", "Standard" }, { "Adam", "Adam" }, { "Benjamin", "Benjamin" }, { "Beth", "Beth" }, 
              { "Bobby", "Bobby" }, { "Caleb", "Caleb (whisper)" }, { "David", "David" }, { "Robert", "Robert" } } },
        { "dectalk", "DECtalk", 
            { { "en-us", "American" } },
            { { "p", "Perfect Paul" }, { "h", "Huge Harry" }, { "f", "Frail Frank" }, { "d", "Doctor Dennis" }, 
              { "b", "Beautiful Betty" }, { "u", "Uppity Ursula" }, { "r", "Rough Rita" }, { "w", "Whispering Wendy" }, 
              { "k", "Kit the Kid" } }, 300, 35 }
    };
    return list;
}

static string envOr(const char* name, const char* other) {
    const char* v = getenv(name);
    return v && v[0] ? v : other;
}
static string espeakProgram() { return envOr("AMP_ESPEAK", "/usr/bin/espeak-ng"); }
static string tgsbProgram() { return envOr("AMP_TGSB", "/usr/bin/amp-server-tgsb"); }
static string tgsbPacks() { return envOr("AMP_TGSB_PACKS", "/usr/share/ampersand/amp-server/tgsb"); }
static string dectalkDir() { return envOr("AMP_DECTALK_DIR", "/usr/local/lib/ampersand-dectalk"); }

static bool available(const string& engine) {
    auto runs = [](const string& f) { return access(f.c_str(), X_OK) == 0; };
    if (engine == "espeak")
        return runs(espeakProgram());
    // (TGSpeechBox gets its pronunciation from eSpeak NG's library)
    if (engine == "tgsb")
        return runs(tgsbProgram()) && runs(tgsbPacks());
    return runs(dectalkDir() + "/say");
}

static bool has(const Choices& c, const string& v) {
    return any_of(c.begin(), c.end(), [&v](const auto& p) { return p.first == v; });
}

static const Engine* findEngine(const string& id) {
    for (const Engine& e : engineList())
        if (id == e.id)
            return &e;
    return nullptr;
}

SpeechService::Settings SpeechService::parse(const json& cfg) {
    auto str = [&cfg](const char* k) {
        return cfg.contains(k) && cfg[k].is_string() ? cfg[k].get<string>() : string();
    };
    auto num = [&str](const char* k, int other, int low, int high) {
        const string v = str(k);
        char* end = nullptr;
        const long n = strtol(v.c_str(), &end, 10);
        return v.empty() || *end ? other : (int)clamp(n, (long)low, (long)high);
    };
    Settings s;
    s.on = str("speechEnable") == "1";
    const Engine* e = findEngine(str("speechEngine"));
    if (e)
        s.engine = e->id;
    else
        e = findEngine(s.engine);
    s.accent = has(e->accents, str("speechAccent")) ? str("speechAccent") : e->accents[0].first;
    s.voice = has(e->voices, str("speechVoice")) ? str("speechVoice") : e->voices[0].first;
    s.rate = num("speechRate", e->rate, 80, 500);
    s.pitch = num("speechPitch", e->pitch, 0, 100);
    s.duck = num("speechDuck", s.duck, 0, 40);
    s.hold = str("speechHold") == "1";
    s.all = str("speechAnnounce") != "commands";
    s.messages = str("speechMessages") == "1";
    if (str("speechNames") == "call" || str("speechNames") == "both")
        s.names = str("speechNames");
    s.level = num("speechLevel", s.level, -20, 12);
    return s;
}

json SpeechService::engines() {
    json a = json::array();
    for (const Engine& e : engineList()) {
        json o;
        o["id"] = e.id;
        o["name"] = e.name;
        o["available"] = available(e.id);
        o["accents"] = e.accents;
        o["voices"] = e.voices;
        o["rate"] = to_string(e.rate);
        o["pitch"] = to_string(e.pitch);
        a.push_back(o);
    }
    return a;
}

string SpeechService::spellCalls(const string& text) {
    static const regex CALL("\\b(?:[A-Z]{1,2}|[0-9][A-Z])[0-9][A-Z]{1,4}\\b");
    string r;
    size_t at = 0;
    for (sregex_iterator i(text.begin(), text.end(), CALL), end; i != end; ++i) {
        r += text.substr(at, i->position() - at);
        const string call = i->str();
        for (size_t k = 0; k < call.size(); k++)
            r += (k ? " " : "") + string(1, call[k]);
        at = i->position() + call.size();
    }
    return r + text.substr(at);
}

string SpeechService::spellLetters(const string& text, bool dectalk) {
    // DECtalk takes a letter after a number for part of an address or a measure (ex: 
    // "W 6 E K" is "W six East K"), and a whole call sign for words ("W6EK" is "W six eck", 
    // "N5LB" is "N five pounds"). Phonemes are said as they are.
    static const map<char, const char*> DECTALK = { 
        { 'A', "'ey" }, { 'B', "b'iy" }, { 'C', "s'iy" }, { 'D', "d'iy" }, { 'E', "'iy" }, { 'F', "'ehf" }, 
        { 'G', "jh'iy" }, { 'H', "'eych" }, { 'I', "'ay" }, { 'J', "jh'ey" }, { 'K', "k'ey" }, { 'L', "'ehl" }, 
        { 'M', "'ehm" }, { 'N', "'ehn" }, { 'O', "'ow" }, { 'P', "p'iy" }, { 'Q', "k'yu" }, { 'R', "'aar" }, 
        { 'S', "'ehs" }, { 'T', "t'iy" }, { 'U', "yx'uw" }, { 'V', "v'iy" }, { 'W', "d'ahbelyxuw" }, 
        { 'X', "'ehks" }, { 'Y', "w'ay" }, { 'Z', "z'iy" } };
    // Is there a single letter or digit there?
    const long n = text.size();
    auto single = [&text, n](long i) {
        return i >= 0 && i < n && isalnum((unsigned char)text[i]) && (i == 0 || text[i - 1] == ' ') &&
            (i == n - 1 || !isalnum((unsigned char)text[i + 1]));
    };
    string r;
    for (long i = 0; i < n; i++) {
        const char c = text[i];
        const bool spelled = c >= 'A' && c <= 'Z' && single(i) && 
            (single(i - 2) || (i + 1 < n && text[i + 1] == ' ' && single(i + 2)));
        if (spelled && dectalk)
            r += string("[") + DECTALK.at(c) + "]";
        // (otherwise the one in "a dog")
        else if (spelled && c == 'A')
            r += "eh";
        else
            r += c;
    }
    return r;
}

string SpeechService::cleanText(const string& text) {
    string r;
    for (char c : text.substr(0, MAX_TEXT))
        r += (unsigned char)c < ' ' || c == 0x7f || strchr("[]{}<>|\\^~`", c) ? ' ' : c;
    // (not cut inside a character)
    while (text.size() > MAX_TEXT && !r.empty() && (r.back() & 0x80)) {
        const bool first = (r.back() & 0xC0) == 0xC0;
        r.pop_back();
        if (first)
            break;
    }
    return r;
}

/** 
 * Runs a program (no shell) with something to read, and gets what it writes.
 */
static bool runProgram(const vector<string>& args, const string& dir, const string& input, 
    string& output, string& err) {

    int in[2], out[2];
    if (pipe2(in, O_CLOEXEC) != 0) {
        err = "no pipe";
        return false;
    }
    if (pipe2(out, O_CLOEXEC) != 0) {
        close(in[0]);
        close(in[1]);
        err = "no pipe";
        return false;
    }
    // (it fits in the pipe: written before there is anyone who could close the other end)
    const bool written = write(in[1], input.data(), input.size()) == (ssize_t)input.size();
    close(in[1]);
    vector<char*> argv;
    for (const string& a : args)
        argv.push_back(const_cast<char*>(a.c_str()));
    argv.push_back(nullptr);

    const pid_t pid = written ? fork() : -1;
    if (pid == 0) {
        // (only what is safe after a fork of a program with threads)
        dup2(in[0], 0);
        dup2(out[1], 1);
        const int null = open("/dev/null", O_WRONLY);
        if (null >= 0)
            dup2(null, 2);
        close_range(3, ~0U, 0);
        // The server's own real-time priority isn't for this
        sched_param normal = {};
        sched_setscheduler(0, SCHED_OTHER, &normal);
        if (nice(10) == -1) { }
        const rlimit memory = { 256u << 20, 256u << 20 }, cpu = { 15, 15 }, core = { 0, 0 };
        setrlimit(RLIMIT_AS, &memory);
        setrlimit(RLIMIT_CPU, &cpu);
        setrlimit(RLIMIT_CORE, &core);
        if (dir.empty() || chdir(dir.c_str()) == 0)
            execv(argv[0], argv.data());
        _exit(127);
    }
    close(in[0]);
    close(out[1]);
    if (pid < 0) {
        close(out[0]);
        err = "couldn't be started";
        return false;
    }

    // (a minute of 22 kHz audio is under 3 MB)
    const size_t most = 8u << 20;
    const auto due = chrono::steady_clock::now() + chrono::milliseconds(TIMEOUT_MS);
    bool ok = false;
    while (output.size() < most) {
        const auto left = chrono::duration_cast<chrono::milliseconds>(due - chrono::steady_clock::now()).count();
        if (left <= 0)
            break;
        pollfd p = { out[0], POLLIN, 0 };
        const int rc = poll(&p, 1, (int)left);
        if (rc < 0 && errno == EINTR)
            continue;
        if (rc <= 0)
            break;
        char buf[16384];
        const ssize_t n = read(out[0], buf, sizeof(buf));
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0) {
            ok = n == 0;
            break;
        }
        output.append(buf, n);
    }
    close(out[0]);
    if (!ok)
        kill(pid, SIGKILL);
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) { }
    if (!ok)
        err = "took too long, or said too much";
    else if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        err = WIFEXITED(status) ? "failed (" + to_string(WEXITSTATUS(status)) + ")" : 
            "stopped (signal " + to_string(WTERMSIG(status)) + ")";
        ok = false;
    }
    return ok;
}

/** 
 * Any rate to 48K (a windowed sinc: the engines speak at 11025, 16000 and 22050 Hz). The
 * filter is worked out once for each position between two samples, of which there are few 
 * (ex: 320 for 22050 Hz): this has to be quick on a small computer.
 */
static void to48k(const vector<int16_t>& in, unsigned rate, vector<int16_t>& out) {
    const int HALF = 16, TAPS = 2 * HALF;
    const unsigned g = gcd(rate, 48000u), phases = 48000 / g, step = rate / g;
    vector<float> filter((size_t)phases * TAPS);
    for (unsigned p = 0; p < phases; p++) {
        double total = 0;
        double w[TAPS];
        for (int t = 0; t < TAPS; t++) {
            const double x = (double)p / phases - (t - HALF + 1);
            w[t] = (fabs(x) < 1e-9 ? 1.0 : sin(M_PI * x) / (M_PI * x)) * (0.5 + 0.5 * cos(M_PI * x / HALF));
            total += w[t];
        }
        for (int t = 0; t < TAPS; t++)
            filter[(size_t)p * TAPS + t] = w[t] / total;
    }
    // (silence around it, so that the filter never reaches outside)
    vector<float> padded(in.size() + TAPS, 0.0f);
    copy(in.begin(), in.end(), padded.begin() + HALF - 1);
    out.assign((uint64_t)in.size() * phases / step, 0);
    for (size_t i = 0; i < out.size(); i++) {
        const uint64_t at = (uint64_t)i * step;
        const float* a = &padded[at / phases];
        const float* w = &filter[(at % phases) * TAPS];
        float sum = 0;
        for (int t = 0; t < TAPS; t++)
            sum += a[t] * w[t];
        out[i] = (int16_t)clamp(lroundf(sum), -32768L, 32767L);
    }
}

bool SpeechService::speak(const Settings& s, const string& text, vector<int16_t>& pcm48, string& err) {

    pcm48.clear();
    const string say = spellCalls(cleanText(text));
    if (say.find_first_not_of(' ') == string::npos) {
        err = "there is nothing to say";
        return false;
    }
    if (!available(s.engine)) {
        const Engine* e = findEngine(s.engine);
        err = string(e ? e->name : "that engine") + " isn't installed";
        return false;
    }

    vector<string> args;
    string dir, input;
    unsigned rate = 0;
    bool wav = true;
    if (s.engine == "espeak") {
        args = { espeakProgram(), "-b", "1", "-v", s.accent + (s.voice.empty() ? "" : "+" + s.voice), 
            "-s", to_string(s.rate), "-p", to_string(min(s.pitch, 99)), "--stdin", "--stdout" };
        input = spellLetters(say, false);
    }
    else if (s.engine == "tgsb") {
        // Its normal speed is about 264 words a minute, and it goes from half to 
        // twice that, or to twice that again with its boost
        double r = 100.0 * log2(s.rate / 264.0);
        const bool boost = r > 100;
        if (boost)
            r -= 100;
        args = { tgsbProgram(), "--espeak", "--packdir", tgsbPacks(), "--lang", s.accent, 
            "--samplerate", "22050", "--rate", to_string(clamp((int)lround(r), -100, 100)), 
            "--pitch", to_string(s.pitch), "--text", spellLetters(say, false) };
        if (boost)
            args.push_back("--rate-boost");
        if (!s.voice.empty()) {
            args.push_back("--voice");
            args.push_back(s.voice);
        }
        rate = 22050;
        wav = false;
    }
    else {
        // What its voices are pitched at (Hz)
        static const map<string, int> PITCH = { { "p", 122 }, { "h", 89 }, { "f", 155 }, { "d", 110 }, 
            { "b", 208 }, { "u", 240 }, { "r", 106 }, { "w", 200 }, { "k", 306 } };
        dir = dectalkDir();
        args = { dir + "/say", "-p" };
        const string v = PITCH.count(s.voice) ? s.voice : "p";
        input = "[:n" + v + "][:rate " + to_string(s.rate) + "]";
        if (s.pitch != 50)
            input += "[:dv ap " + to_string(clamp((int)lround(PITCH.at(v) * pow(2.0, (s.pitch - 50) / 50.0)), 
                50, 350)) + "]";
        input += "[:phoneme arpabet speak on]" + spellLetters(say, true);
    }

    string data;
    if (!runProgram(args, dir, input, data, err))
        return false;
    size_t from = 0;
    if (wav) {
        // (the sizes in the header aren't right in what is written to a pipe)
        const size_t d = data.compare(0, 4, "RIFF") == 0 ? data.find("data", 12) : string::npos;
        if (d == string::npos || data.size() < d + 8) {
            err = "didn't give any audio";
            return false;
        }
        rate = (unsigned char)data[24] | (unsigned char)data[25] << 8 | (unsigned char)data[26] << 16;
        from = d + 8;
    }
    vector<int16_t> pcm((data.size() - from) / 2);
    memcpy(pcm.data(), data.data() + from, pcm.size() * 2);
    if (pcm.empty() || rate < 8000 || rate > 48000) {
        err = "didn't give any audio";
        return false;
    }
    to48k(pcm, rate, pcm48);
    Loudness::trimSilence48k(pcm48, -55.0, 10, 40);
    Loudness::normalize48k(pcm48, TARGET_LUFS + s.level, -1.0);
    return true;
}

string SpeechService::wav48k(const vector<int16_t>& pcm48) {
    string r;
    auto le = [&r](uint32_t v, int bytes) { for (int i = 0; i < bytes; i++) r += (char)(v >> (8 * i)); };
    const uint32_t size = pcm48.size() * 2;
    r = "RIFF";
    le(36 + size, 4);
    r += "WAVEfmt ";
    le(16, 4); le(1, 2); le(1, 2); le(48000, 4); le(96000, 4); le(2, 2); le(16, 2);
    r += "data";
    le(size, 4);
    r.append((const char*)pcm48.data(), size);
    return r;
}

SpeechService::SpeechService(Log& log, MessageConsumer& out) : _log(log), _out(out) {
}

SpeechService::~SpeechService() {
    {
        lock_guard<mutex> lock(_mutex);
        _stop = true;
    }
    _wake.notify_all();
    if (_thread.joinable())
        _thread.join();
}

void SpeechService::start() {
    _thread = thread([this]() { _loop(); });
}

void SpeechService::setSettings(const Settings& s) {
    lock_guard<mutex> lock(_mutex);
    _settings = s;
}

void SpeechService::consume(const Message& msg) {
    if (msg.getType() != Message::Type::TTS_REQ && msg.getType() != Message::Type::TTS_FILE_REQ)
        return;
    {
        lock_guard<mutex> lock(_mutex);
        if (_settings.on && msg.getType() == Message::Type::TTS_REQ && msg.size() == sizeof(PayloadTTS) &&
            _queue.size() < MAX_QUEUED) {
            _queue.push_back(MessageCarrier(msg));
            _wake.notify_one();
            return;
        }
    }
    // Nothing is said, but the call that asked waits for the end of it
    _end(msg);
}

void SpeechService::_end(const Message& req) {
    MessageEmpty res(Message::Type::TTS_END, 0, 0, 0);
    res.setSource(req.getDestBusId(), req.getDestCallId());
    res.setDest(req.getSourceBusId(), req.getSourceCallId());
    _out.consume(res);
}

void SpeechService::_loop() {
    setThreadName("amp-speech");
    lowerThreadPriority();
    while (true) {
        unique_lock<mutex> lock(_mutex);
        _wake.wait(lock, [this]() { return _stop || !_queue.empty(); });
        if (_stop)
            return;
        const MessageCarrier req = _queue.front();
        _queue.pop_front();
        const Settings s = _settings;
        lock.unlock();

        PayloadTTS payload;
        memcpy((void*)&payload, req.body(), sizeof(payload));
        payload.req[sizeof(payload.req) - 1] = 0;
        if (s.on && !TTSCancel::isCancelled(req.getSourceCallId())) {
            vector<int16_t> pcm;
            string err;
            const auto t0 = chrono::steady_clock::now();
            if (speak(s, payload.req, pcm, err)) {
                _log.info("Speech (%s, %d ms): %s", s.engine.c_str(), (int)chrono::duration_cast<chrono::milliseconds>(
                    chrono::steady_clock::now() - t0).count(), cleanText(payload.req).c_str());
                pcm.insert(pcm.begin(), (size_t)max(LEAD_MS, min(payload.preSilenceMs, 5000u)) * 48, 0);
                pcm.insert(pcm.end(), (size_t)min(payload.postSilenceMs, 5000u) * 48, 0);
                pcm.resize((pcm.size() + BLOCK_SIZE_48K - 1) / BLOCK_SIZE_48K * BLOCK_SIZE_48K);
                for (size_t i = 0; i < pcm.size(); i += BLOCK_SIZE_48K) {
                    MessageCarrier res(Message::Type::TTS_AUDIO, CODECType::IAX2_CODEC_PCM_48K, 
                        BLOCK_SIZE_48K * sizeof(int16_t), (const uint8_t*)&pcm[i], 0, 0);
                    res.setSource(req.getDestBusId(), req.getDestCallId());
                    res.setDest(req.getSourceBusId(), req.getSourceCallId());
                    _out.consume(res);
                }
            } else
                _log.error("Speech: %s %s", s.engine.c_str(), err.c_str());
        }
        _end(req);
    }
}

    }
}
