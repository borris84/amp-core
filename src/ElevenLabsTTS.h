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
#include <deque>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace kc1fsz {
    namespace amp {

class SpeechCache;

/**
 * Speech from ElevenLabs: POST <url>/v1/text-to-speech/<voice>?output_format=
 * pcm_48000 with the API key in xi-api-key, {"text", "model_id"} in the body
 * (and "language_code" for a language other than English, unless the model
 * has refused it), 48 kHz 16-bit mono back. What was said before is kept (the last 64 phrases,
 * and on disk with a SpeechCache) so that it isn't paid for again. Not thread-safe (the TTS
 * thread uses it).
 */
class ElevenLabsTTS {
public:

    struct Config {
        std::string apiKey;
        std::string voiceId;
        std::string model = "eleven_v4_turbo";
        std::string url = "https://api.elevenlabs.io";
        long timeoutSec = 20;
        // How fast the voice speaks (1.0 normal); 0: the voice's own setting.
        // The voice's other settings are read from ElevenLabs and sent with it,
        // so that only the speed changes.
        double speed = 0;
    };

    explicit ElevenLabsTTS(const Config& c) : _config(c) { }

    /**
     * The key, voice, model and URL from AMP_ELEVENLABS_API_KEY, _VOICE_ID, 
     * _MODEL and _URL (not the speed).
     */
    static Config configFromEnv();

    /**
     * The languages that the model speaks (GET <url>/v1/models: a list of
     * models, each with its "model_id" and "languages": [{"language_id", "name"}]).
     * @param languages Their ids, lower case ("en", "fr", "pt-br"...).
     */
    static bool fetchModelLanguages(const Config& config, std::set<std::string>& languages,
        std::string& err);

    /** The model's languages in a reply from /v1/models (public for tests). */
    static bool parseModelLanguages(const std::string& reply, const std::string& model,
        std::set<std::string>& languages, std::string& err);

    bool configured() const { return !_config.apiKey.empty() && !_config.voiceId.empty(); }
    const Config& config() const { return _config; }

    /**
     * @param pcm48k The speech (48 kHz).
     * @param cached True if it came from what was said before.
     * @returns false (and why) if there is none.
     */
    bool synthesize(const std::string& text, std::vector<int16_t>& pcm48k, bool& cached,
        std::string& err) { return synthesize(text, "", "", pcm48k, cached, err); }

    /**
     * @param language ISO 639-1 ("fr"), sent as language_code; empty: none.
     * @param tag Goes in front of the text ("[Australian accent]"); may be empty.
     */
    bool synthesize(const std::string& text, const std::string& language, const std::string& tag,
        std::vector<int16_t>& pcm48k, bool& cached, std::string& err);

    /**
     * False once the model has refused a language_code (some don't take it):
     * the text, in its language, is sent without it from then on.
     */
    bool languageCodeAccepted() const { return _languageCodeOk; }

    /** Speech is also kept here (may be null: only in memory). */
    void setDiskCache(SpeechCache* c) { _disk = c; }

    /** Why the last speech couldn't be kept on disk (then cleared); empty: it was. */
    std::string takeDiskError() { std::string e; e.swap(_diskError); return e; }

    /**
     * What speech is kept under: the model, voice, speed, language and the
     * words (another voice or speed isn't the same speech).
     */
    std::string cacheKey(const std::string& text, const std::string& language,
        const std::string& tag) const;

private:

    // The voice's stored settings (with the speed), when a speed is set
    bool _fetchVoiceSettings(std::string& err);
    std::string _voiceSettings;
    bool _haveVoiceSettings = false;

    bool _post(const std::string& text, const std::string& language, std::string& reply,
        long& code, std::string& err);
    bool _languageCodeOk = true;

    Config _config;
    std::map<std::string, std::vector<int16_t>> _cache;
    std::deque<std::string> _order;
    static const unsigned CACHE_MAX = 64;
    SpeechCache* _disk = nullptr;
    std::string _diskError;
};

    }
}
