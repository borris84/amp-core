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
 The voices that are installed in Windows (SAPI 5), and the ones of Windows 10 and 11 
 (OneCore), which SAPI can use too. They speak into memory, not to a sound device.
*/
#define INITGUID
#include <windows.h>
#include <objbase.h>
#include <sapi.h>

#include <cmath>
#include <cstring>
#include <mutex>

#include "SpeechEngines.h"

using namespace std;

namespace kc1fsz {
    namespace amp {

// The longest that a piece of speech may take to make
static const unsigned TIMEOUT_MS = 15000;
static const unsigned RATE = 22050;
// (a minute of that)
static const size_t MAX_BYTES = 60 * RATE * 2;
static const wchar_t* CATEGORIES[] = { SPCAT_VOICES, 
    L"HKEY_LOCAL_MACHINE\\SOFTWARE\\Microsoft\\Speech_OneCore\\Voices" };

// SPDFID_WaveFormatEx (not in every library)
static const GUID WAVE_FORMAT = { 0xc31adbae, 0x527f, 0x4ff5, { 0xa2, 0x30, 0xf6, 0x2b, 0xb6, 0x1f, 0xf7, 0x0c } };

/** COM, for as long as a thread needs it */
struct Com {
    const HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    ~Com() { if (SUCCEEDED(hr)) CoUninitialize(); }
};

template<class T> struct Ref {
    T* p = nullptr;
    Ref() { }
    Ref(const Ref&) = delete;
    Ref& operator=(const Ref&) = delete;
    ~Ref() { if (p) p->Release(); }
    T* operator->() const { return p; }
};

static string toUtf8(const wchar_t* w) {
    const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    string r(n > 0 ? n : 1, 0);
    WideCharToMultiByte(CP_UTF8, 0, w, -1, r.data(), n, nullptr, nullptr);
    r.resize(strlen(r.c_str()));
    return r;
}

static wstring toWide(const string& s) {
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    wstring r(n > 0 ? n : 1, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, r.data(), n);
    r.resize(wcslen(r.c_str()));
    return r;
}

// (ex: "Microsoft David - English (United States)")
static string voiceName(ISpObjectToken* token) {
    wchar_t* name = nullptr;
    string r;
    if (SUCCEEDED(token->GetStringValue(nullptr, &name)) && name) {
        r = toUtf8(name);
        CoTaskMemFree(name);
    }
    return r;
}

/** Calls f(token, id) for each voice, until it returns true */
template<class F> static void eachVoice(F f) {
    for (const wchar_t* c : CATEGORIES) {
        Ref<ISpObjectTokenCategory> category;
        Ref<IEnumSpObjectTokens> tokens;
        if (FAILED(CoCreateInstance(CLSID_SpObjectTokenCategory, nullptr, CLSCTX_ALL, IID_ISpObjectTokenCategory, 
                (void**)&category.p)) || FAILED(category->SetId(c, FALSE)) ||
            FAILED(category->EnumTokens(nullptr, nullptr, &tokens.p)) || !tokens.p)
            continue;
        while (true) {
            Ref<ISpObjectToken> token;
            if (tokens->Next(1, &token.p, nullptr) != S_OK || !token.p)
                break;
            wchar_t* id = nullptr;
            if (FAILED(token->GetId(&id)) || !id)
                continue;
            const string name = toUtf8(id);
            CoTaskMemFree(id);
            if (f(token.p, name))
                return;
        }
    }
}

vector<SpeechEngine> engineList() {
    SpeechEngine e;
    e.id = "sapi";
    e.name = "Windows voices (SAPI)";
    e.accents = { { "", "The voice's own" } };
    e.voices = { { "", "Windows' default voice" } };
    Com com;
    eachVoice([&e](ISpObjectToken* token, const string& id) {
        string name = voiceName(token);
        if (name.empty())
            name = id.substr(id.rfind('\\') + 1);
        for (const auto& v : e.voices)
            if (v.second == name)
                return false;
        e.voices.push_back({ id, name });
        return false;
    });
    return { e };
}

bool engineAvailable(const string& engine) {
    if (engine != "sapi")
        return false;
    Com com;
    Ref<ISpVoice> voice;
    return SUCCEEDED(CoCreateInstance(CLSID_SpVoice, nullptr, CLSCTX_ALL, IID_ISpVoice, (void**)&voice.p));
}

bool engineSpeak(const SpeechService::Settings& s, const string& say, vector<int16_t>& pcm, 
    unsigned& rate, string& err) {

    // (one at a time: not every voice is made for more)
    static mutex one;
    lock_guard<mutex> lock(one);
    auto failed = [&err](const char* what, HRESULT hr) {
        char t[80];
        snprintf(t, sizeof(t), "%s (error 0x%08lx)", what, (unsigned long)hr);
        err = t;
        return false;
    };

    Com com;
    Ref<ISpVoice> voice;
    HRESULT hr = CoCreateInstance(CLSID_SpVoice, nullptr, CLSCTX_ALL, IID_ISpVoice, (void**)&voice.p);
    if (FAILED(hr))
        return failed("couldn't be started", hr);

    // Into memory
    Ref<IStream> memory;
    Ref<ISpStream> stream;
    WAVEFORMATEX format = {};
    format.wFormatTag = WAVE_FORMAT_PCM;
    format.nChannels = 1;
    format.nSamplesPerSec = RATE;
    format.wBitsPerSample = 16;
    format.nBlockAlign = 2;
    format.nAvgBytesPerSec = RATE * 2;
    if (FAILED(hr = CreateStreamOnHGlobal(nullptr, TRUE, &memory.p)) ||
        FAILED(hr = CoCreateInstance(CLSID_SpStream, nullptr, CLSCTX_ALL, IID_ISpStream, (void**)&stream.p)) ||
        FAILED(hr = stream->SetBaseStream(memory.p, WAVE_FORMAT, &format)) ||
        FAILED(hr = voice->SetOutput(stream.p, TRUE)))
        return failed("couldn't be set up", hr);

    if (!s.voice.empty()) {
        bool found = false;
        eachVoice([&](ISpObjectToken* token, const string& id) {
            if (id != s.voice)
                return false;
            found = true;
            hr = voice->SetVoice(token);
            return true;
        });
        if (!found) {
            err = "doesn't have that voice any more";
            return false;
        }
        if (FAILED(hr))
            return failed("can't use that voice", hr);
    }

    // -10 is a third of the voice's normal speed (about 180 words a minute), and 10 three times that
    voice->SetRate(max(-10L, min(10L, lround(10.0 * log(s.rate / 180.0) / log(3.0)))));
    const long pitch = max(-10L, min(10L, lround((s.pitch - 50) / 5.0)));
    string xml;
    for (char c : say)
        xml += c == '&' ? string("&amp;") : string(1, c);
    xml = SpeechService::spellLetters(xml, SpeechService::Letters::SAPI);
    if (pitch != 0)
        xml = "<pitch absmiddle=\"" + to_string(pitch) + "\">" + xml + "</pitch>";
    hr = voice->Speak(toWide(xml).c_str(), SPF_ASYNC | SPF_IS_XML, nullptr);
    if (FAILED(hr))
        return failed("couldn't speak", hr);
    if (voice->WaitUntilDone(TIMEOUT_MS) != S_OK) {
        voice->Speak(nullptr, SPF_ASYNC | SPF_PURGEBEFORESPEAK, nullptr);
        voice->WaitUntilDone(2000);
        err = "took too long";
        return false;
    }

    STATSTG info = {};
    if (FAILED(hr = memory->Stat(&info, STATFLAG_NONAME)))
        return failed("didn't give any audio", hr);
    if (info.cbSize.QuadPart > MAX_BYTES) {
        err = "said too much";
        return false;
    }
    pcm.resize((size_t)info.cbSize.QuadPart / 2);
    LARGE_INTEGER start = {};
    ULONG got = 0;
    if (!pcm.empty() && (FAILED(hr = memory->Seek(start, STREAM_SEEK_SET, nullptr)) ||
        FAILED(hr = memory->Read(pcm.data(), (ULONG)(pcm.size() * 2), &got))))
        return failed("didn't give any audio", hr);
    pcm.resize(got / 2);
    rate = RATE;
    return true;
}

    }
}
