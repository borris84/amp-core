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
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "SpeechService.h"

namespace kc1fsz {
    namespace amp {

/**
 * What SpeechService speaks with, which is up to the system: SpeechEnginesLinux.cpp, 
 * SpeechEnginesSapi.cpp (Windows) or SpeechEnginesApple.mm (Mac). All of it is safe from any thread.
 */
struct SpeechEngine {
    typedef std::vector<std::pair<std::string, std::string>> Choices;
    std::string id, name;
    // What is saved, and what the web page calls it. The first one is the default.
    Choices accents, voices;
    // Where its speed and pitch start
    int rate = 220, pitch = 50;
    // Whether it takes commands of its own (Settings::init)
    bool init = false;
    /** 
     * For an engine that is slow on a small computer: gives the speech while it goes on making 
     * the rest (nullptr: it can't).
     * @param rate Set before the first audio, with
     * @param lufs how loud this engine is by itself (it has to be about the same for any text)
     * @param sink Gets the audio, and about how many samples there will be in all. False stops it.
     */
    typedef std::function<bool(const int16_t* pcm, size_t n, size_t total)> Sink;
    bool (*stream)(const SpeechService::Settings& s, const std::string& say, unsigned& rate, 
        double& lufs, const Sink& sink, std::string& err) = nullptr;
};

/** At least one; the first one is the default */
std::vector<SpeechEngine> engineList();
bool engineAvailable(const std::string& engine);
/** 
 * @param say Clean text, with call signs already spelled 
 * @param pcm Mono, at the rate that it gives 
 */
bool engineSpeak(const SpeechService::Settings& s, const std::string& say, std::vector<int16_t>& pcm, 
    unsigned& rate, std::string& err);

    }
}
