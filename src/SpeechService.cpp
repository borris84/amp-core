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
#include "SpeechEngines.h"
#include "SpeechService.h"
#include "TTSCancel.h"
#include "ThreadUtil.h"

using namespace std;
using json = nlohmann::json;

namespace kc1fsz {
    namespace amp {

// A radio that is keyed by the speech has this long to come up
static const unsigned LEAD_MS = 300;
static const size_t MAX_TEXT = 1000, MAX_QUEUED = 10, MAX_INIT = 500;
static const double TARGET_LUFS = -23.0;

static bool has(const SpeechEngine::Choices& c, const string& v) {
    return any_of(c.begin(), c.end(), [&v](const auto& p) { return p.first == v; });
}

static const SpeechEngine* findEngine(const vector<SpeechEngine>& list, const string& id) {
    for (const SpeechEngine& e : list)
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
    const vector<SpeechEngine> list = engineList();
    const SpeechEngine* e = findEngine(list, str("speechEngine"));
    if (!e)
        e = &list[0];
    s.engine = e->id;
    s.accent = has(e->accents, str("speechAccent")) ? str("speechAccent") : e->accents[0].first;
    s.voice = has(e->voices, str("speechVoice")) ? str("speechVoice") : e->voices[0].first;
    s.rate = num("speechRate", e->rate, 80, 500);
    s.pitch = num("speechPitch", e->pitch, 0, 100);
    s.duck = num("speechDuck", s.duck, 0, 40);
    s.hold = str("speechHold") == "1";
    s.all = str("speechAnnounce") != "commands";
    s.network = str("speechAnnounce") == "network";
    s.messages = str("speechMessages") == "1";
    if (str("speechNames") == "call" || str("speechNames") == "both")
        s.names = str("speechNames");
    s.level = num("speechLevel", s.level, -20, 12);
    s.init = cleanInit(str("speechInit"));
    return s;
}

SpeechService::Settings SpeechService::usable(const Settings& s) {
    if (engineAvailable(s.engine))
        return s;
    for (const SpeechEngine& e : engineList()) {
        if (!engineAvailable(e.id))
            continue;
        Settings r = s;
        r.engine = e.id;
        r.accent = e.accents[0].first;
        r.voice = e.voices[0].first;
        r.rate = e.rate;
        r.pitch = e.pitch;
        r.init.clear();
        return r;
    }
    return s;
}

json SpeechService::engines() {
    json a = json::array();
    for (const SpeechEngine& e : engineList()) {
        json o;
        o["id"] = e.id;
        o["name"] = e.name;
        o["available"] = engineAvailable(e.id);
        o["accents"] = e.accents;
        o["voices"] = e.voices;
        o["rate"] = to_string(e.rate);
        o["pitch"] = to_string(e.pitch);
        o["init"] = e.init;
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

string SpeechService::spellLetters(const string& text, Letters letters) {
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
        if (spelled && letters == Letters::DECTALK)
            r += string("[") + DECTALK.at(c) + "]";
        else if (spelled && letters == Letters::SAPI)
            r += string("<spell>") + c + "</spell>";
        // (otherwise the one in "a dog")
        else if (spelled && c == 'A')
            r += "eh";
        else
            r += c;
    }
    return r;
}

string SpeechService::_init(const string& init, string& err) {
    // (they can be shortened, as DECtalk allows, but are written out here, so that
    // it can't take one for another)
    static const char* ALLOWED[] = { "np", "nb", "nh", "nf", "nd", "nk", "nu", "nr", "nw", "nv", "name", 
        "rate", "volume", "pitch", "dv", "define_voice", "gender", "comma", "cp", "period", "pp", "punctuation" };
    auto wrong = [&err](const string& e) { if (err.empty()) err = e; };
    if (init.size() > MAX_INIT) {
        wrong("the initialization string is too long");
        return "";
    }
    string r;
    size_t at = 0;
    while ((at = init.find_first_not_of(" \t\r\n", at)) != string::npos) {
        const size_t end = init.find(']', at);
        if (init[at] != '[' || end == string::npos) {
            wrong("DECtalk commands are written in brackets, for example [:dv ap 90]");
            break;
        }
        // There can be several in one pair of brackets: [:np :dv ap 90]
        const string inside = init.substr(at + 1, end - at - 1);
        at = end + 1;
        size_t c = inside.find_first_not_of(' ');
        if (c == string::npos || inside[c] != ':') {
            wrong("a DECtalk command starts with a colon, for example [:dv ap 90]");
            continue;
        }
        while (c != string::npos) {
            const size_t next = inside.find(':', c + 1);
            string one = inside.substr(c + 1, next == string::npos ? next : next - c - 1);
            c = next;
            one.erase(one.find_last_not_of(' ') + 1);
            for (char& k : one)
                k = tolower((unsigned char)k);
            const size_t n = min(one.find_first_of(" ,"), one.size());
            const string name = one.substr(0, n), rest = one.substr(n);
            const char* full = nullptr;
            for (const char* a : ALLOWED)
                if (name == a || (!full && name.size() >= 2 && string(a).starts_with(name)))
                    full = a;
            if (!full || rest.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789 ,.+-_") != string::npos) 
                wrong("[:" + cleanText(one) + "] can't be used here");
            else
                r += string("[:") + full + rest + "]";
        }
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
    // A comma right before the end of a sentence (ex: "node 2 0 0 0,."): DECtalk says "comma"
    static const regex COMMA(",+([.:;!?])");
    return regex_replace(r, COMMA, "$1");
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
    // (the parrot's "minus 12db")
    static const regex DB("([0-9]) ?db\\b", regex::icase);
    const string say = spellCalls(regex_replace(cleanText(text), DB, "$1 D B"));
    if (say.find_first_not_of(' ') == string::npos) {
        err = "there is nothing to say";
        return false;
    }
    if (!engineAvailable(s.engine)) {
        const vector<SpeechEngine> list = engineList();
        const SpeechEngine* e = findEngine(list, s.engine);
        err = (e ? e->name : string("that engine")) + " isn't installed";
        return false;
    }

    vector<int16_t> pcm;
    unsigned rate = 0;
    if (!engineSpeak(s, say, pcm, rate, err))
        return false;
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
        const Settings wanted = _settings;
        lock.unlock();
        const Settings s = wanted.on ? usable(wanted) : wanted;
        if (s.engine != wanted.engine)
            _log.info("Speech: %s isn't installed, using %s", wanted.engine.c_str(), s.engine.c_str());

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
