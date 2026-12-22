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
#include <cctype>
#include <cstdio>
#include <cstdlib>

#include <curl/curl.h>

#include <nlohmann/json.hpp>

#include "ElevenLabsTTS.h"
#include "SpeechCache.h"

using namespace std;

namespace kc1fsz {
    namespace amp {

static size_t appendTo(void* data, size_t size, size_t n, void* user) {
    static_cast<string*>(user)->append(static_cast<char*>(data), size * n);
    return size * n;
}

ElevenLabsTTS::Config ElevenLabsTTS::configFromEnv() {
    auto env = [](const char* n, const char* d) { 
        const char* v = getenv(n); return string(v && v[0] ? v : d); };
    Config c;
    c.apiKey = env("AMP_ELEVENLABS_API_KEY", "");
    c.voiceId = env("AMP_ELEVENLABS_VOICE_ID", "");
    c.model = env("AMP_ELEVENLABS_MODEL", c.model.c_str());
    c.url = env("AMP_ELEVENLABS_URL", c.url.c_str());
    return c;
}

bool ElevenLabsTTS::parseModelLanguages(const string& reply, const string& model,
    set<string>& languages, string& err) {
    languages.clear();
    nlohmann::json j = nlohmann::json::parse(reply, nullptr, false);
    if (!j.is_array()) {
        err = "the list of models isn't a JSON list";
        return false;
    }
    for (const auto& m : j) {
        if (!m.is_object() || !m.contains("model_id") || !m["model_id"].is_string() ||
            m["model_id"].get<string>() != model)
            continue;
        if (m.contains("languages") && m["languages"].is_array()) {
            for (const auto& l : m["languages"]) {
                if (!l.is_object() || !l.contains("language_id") || !l["language_id"].is_string())
                    continue;
                string id;
                for (char c : l["language_id"].get<string>())
                    id += (char)tolower((unsigned char)c);
                if (!id.empty())
                    languages.insert(id);
            }
        }
        if (languages.empty()) {
            err = "the model " + model + " has no languages in the list";
            return false;
        }
        return true;
    }
    err = "the model " + model + " isn't in the list of models";
    return false;
}

bool ElevenLabsTTS::fetchModelLanguages(const Config& config, set<string>& languages, string& err) {
    CURL* curl = curl_easy_init();
    if (!curl) {
        err = "no curl";
        return false;
    }
    const string url = config.url + "/v1/models";
    const string keyHeader = "xi-api-key: " + config.apiKey;
    curl_slist* headers = curl_slist_append(nullptr, keyHeader.c_str());
    string reply;
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, appendTo);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &reply);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, config.timeoutSec);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "ampersand");
    const CURLcode rc = curl_easy_perform(curl);
    long code = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
    curl_slist_free_all(headers);
    curl_easy_cleanup(curl);
    if (rc != CURLE_OK) {
        err = curl_easy_strerror(rc);
        return false;
    }
    if (code != 200) {
        err = "models: HTTP " + to_string(code);
        return false;
    }
    return parseModelLanguages(reply, config.model, languages, err);
}

bool ElevenLabsTTS::_fetchVoiceSettings(string& err) {
    CURL* curl = curl_easy_init();
    if (!curl) {
        err = "no curl";
        return false;
    }
    const string url = _config.url + "/v1/voices/" + _config.voiceId + "/settings";
    const string keyHeader = "xi-api-key: " + _config.apiKey;
    curl_slist* headers = curl_slist_append(nullptr, keyHeader.c_str());
    string reply;
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, appendTo);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &reply);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, _config.timeoutSec);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "ampersand");
    const CURLcode rc = curl_easy_perform(curl);
    long code = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
    curl_slist_free_all(headers);
    curl_easy_cleanup(curl);
    if (rc != CURLE_OK) {
        err = curl_easy_strerror(rc);
        return false;
    }
    if (code != 200) {
        err = "voice settings: HTTP " + to_string(code);
        return false;
    }
    nlohmann::json j = nlohmann::json::parse(reply, nullptr, false);
    if (!j.is_object()) {
        err = "voice settings: not JSON";
        return false;
    }
    // Only the known settings, in case the reply has other things in it
    nlohmann::json vs = nlohmann::json::object();
    for (const char* k : { "stability", "similarity_boost", "style", "use_speaker_boost" })
        if (j.contains(k) && !j[k].is_null())
            vs[k] = j[k];
    vs["speed"] = _config.speed;
    _voiceSettings = vs.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
    _haveVoiceSettings = true;
    return true;
}

bool ElevenLabsTTS::_post(const string& text, const string& language, string& reply, long& code,
    string& err) {
    CURL* curl = curl_easy_init();
    if (!curl) {
        err = "no curl";
        return false;
    }
    const string url = _config.url + "/v1/text-to-speech/" + _config.voiceId + "?output_format=pcm_48000";
    nlohmann::json body;
    body["text"] = text;
    body["model_id"] = _config.model;
    if (!language.empty())
        body["language_code"] = language;
    if (_config.speed > 0) {
        // The voice's other settings go with the speed. If they couldn't be
        // read the speed goes alone (and they are asked for again next time).
        string vsErr;
        if (!_haveVoiceSettings && !_fetchVoiceSettings(vsErr))
            body["voice_settings"] = { { "speed", _config.speed } };
        else
            body["voice_settings"] = nlohmann::json::parse(_voiceSettings);
    }
    const string bodyStr = body.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
    const string keyHeader = "xi-api-key: " + _config.apiKey;
    curl_slist* headers = nullptr;
    headers = curl_slist_append(headers, keyHeader.c_str());
    headers = curl_slist_append(headers, "Content-Type: application/json");
    reply.clear();
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, bodyStr.c_str());
    curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, (long)bodyStr.size());
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, appendTo);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &reply);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, _config.timeoutSec);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "ampersand");
    const CURLcode rc = curl_easy_perform(curl);
    code = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
    curl_slist_free_all(headers);
    curl_easy_cleanup(curl);
    if (rc != CURLE_OK) {
        err = curl_easy_strerror(rc);
        return false;
    }
    return true;
}

string ElevenLabsTTS::cacheKey(const string& text, const string& language, const string& tag) const {
    const string said = tag.empty() ? text : tag + " " + text;
    char speed[16];
    snprintf(speed, sizeof(speed), "%.2f", _config.speed);
    return "1|" + _config.model + "|" + _config.voiceId + "|" + speed + "|" + language + "|" + said;
}

bool ElevenLabsTTS::synthesize(const string& text, const string& language, const string& tag,
    vector<int16_t>& pcm, bool& cached, string& err) {
    cached = false;
    if (!configured()) {
        err = "no API key or voice";
        return false;
    }
    const string said = tag.empty() ? text : tag + " " + text;
    // (the same words in another language, or with another tag, aren't the same speech)
    const string key = cacheKey(text, language, tag);
    auto remember = [&]() {
        _cache[key] = pcm;
        _order.push_back(key);
        while (_order.size() > CACHE_MAX) {
            _cache.erase(_order.front());
            _order.pop_front();
        }
    };
    auto hit = _cache.find(key);
    if (hit != _cache.end()) {
        pcm = hit->second;
        cached = true;
        return true;
    }
    if (_disk && _disk->get(key, pcm)) {
        remember();
        cached = true;
        return true;
    }
    string reply;
    long code = 0;
    if (!_post(said, _languageCodeOk ? language : "", reply, code, err))
        return false;
    // A model that doesn't take language_code says so (400/422): the text is in
    // the language anyway, so it goes again without it
    if ((code == 400 || code == 422) && _languageCodeOk && !language.empty() &&
        reply.find("language") != string::npos) {
        string again;
        long code2 = 0;
        if (_post(said, "", again, code2, err) && code2 == 200) {
            _languageCodeOk = false;
            reply = again;
            code = code2;
        }
    }
    if (code != 200) {
        // (the reason is in the body, ex: {"detail": {"status": "invalid_api_key", ...}})
        string r;
        for (char c : reply.substr(0, 300))
            r += isprint((unsigned char)c) ? c : ' ';
        err = "HTTP " + to_string(code) + (r.empty() ? "" : ": " + r);
        return false;
    }
    // 16-bit little-endian mono
    const size_t n = reply.size() / 2;
    if (n == 0) {
        err = "no audio in the reply";
        return false;
    }
    pcm.resize(n);
    for (size_t i = 0; i < n; i++)
        pcm[i] = (int16_t)((uint8_t)reply[2 * i] | ((uint8_t)reply[2 * i + 1] << 8));
    remember();
    if (_disk) {
        // (not kept on disk is only a cost later, not an error now)
        string diskErr;
        if (!_disk->put(key, pcm, diskErr))
            _diskError = diskErr;
    }
    return true;
}

    }
}
