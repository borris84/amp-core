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

#include <ctime>
#include <map>
#include <random>
#include <functional>
#include <set>
#include <string>
#include <vector>

namespace kc1fsz {
    namespace amp {

/**
 * Builds what the parrot says about a recording, from a template that can be
 * changed. The result is a list of pieces to play in order: things to say, 
 * the caller's own recording, and pauses.
 *
 * The template and the phrases come from a JSON file (all of it is optional, 
 * what isn't there is the built-in wording):
 *
 *   {
 *     "gapMs": 500,
 *     "summary": "{measurements} {level} {tone} {audio}",
 *     "blocks": {
 *       "level.high": [ "Your audio level is a little high.", "Yeah, that's definitely high." ],
 *       "level.veryHigh": [ "Oof! That's way too loud." ],
 *       "hello": "Okay, let's see."
 *     }
 *   }
 *
 * "summary" is the template for everything that is said. A block is a name for a 
 * phrase, or a list of phrases to pick one from at random (never the same one 
 * twice in a row). Text in a template has {names} in it that are replaced:
 *
 *   {audio}            The caller's recording is played here. (If the template doesn't
 *                      have it, it is played at the end.)
 *   {pause} {pause:ms} A pause (gapMs, or the given time).
 *   {level_audio}      A sound file for the level (setLevelAudio), else {level}.
 *   {level}            One of the phrases for how loud it was: the blocks level.veryHigh,
 *                      level.high, level.good, level.low, level.veryLow.
 *   {any block name}   That block (the built-in ones are summary, measurements, 
 *                      peak, average, level.*, tone, pl, dcs).
 *   {a value}          peak_db ("minus 12db", "less than minus 40db"), average_db, 
 *                      level_name ("very high"...), pl_hz ("100 point 0"), pl_db, 
 *                      dcs_code ("0 2 3"), dcs_inverted (", inverted" or nothing), 
 *                      dcs_db, node (the caller's node number, a digit at a time).
 *   {app}              The software that the caller's node runs, by name ("ASL3", 
 *                      "HamVoIP": see App), when it is registered and reporting to
 *                      the stats server; app_version is the version that it reports.
 *   {name?}            A value that may not be there: if it isn't, it says nothing
 *                      but the rest of the phrase is still said ("Your {app?} node").
 *   {{ and }}          A { or } in the text.
 *
 * The words in the values are blocks too (value.*), so that they can be changed 
 * or translated: value.db.negative ("minus {n}db"), value.db.zero ("0db"), 
 * value.db.below ("less than minus {n}db"), value.hz ("{whole} point {tenth}"),
 * value.dcsInverted (", inverted"), value.level.<category> ("very high"...) and
 * value.codec.<codec> ("16K linear"...). Only these can use {n}, {whole} and 
 * {tenth}, and only the first phrase of one is used.
 *
 * "apps" (optional) says which software a version is: a list of 
 * { "match": "<regular expression>", "name": "<what is said>" }, tried in order
 * before the built-in ones (see appName()).
 *
 * Keys that start with "_" are ignored (for comments, and what a translation
 * was made from).
 *
 * A phrase that uses a value that there isn't (ex: pl_hz when there was no PL tone) 
 * says nothing, so a block can be left out when it doesn't apply. A block that is 
 * not mentioned in the template is not said, so "playback": "Here it is." only 
 * speaks if the template has {playback}.
 *
 * Between speech and the recording there is a pause of gapMs unless the template 
 * has its own {pause}.
 */
class ParrotSummary {
public:

    /** What there is to say about a recording. */
    struct Values {
        float peakDb = -96;
        float averageDb = -96;
        // 0 very high, 1 high, 2 good, 3 low, 4 very low, and on the seven-level
        // scale 5 way too high, 6 critically high, 7 nothing (nothing to hear: 
        // only "level.nothing" is said and the recording isn't played). -1 if 
        // the levels aren't being judged.
        int levelCategory = -1;
        bool havePl = false;
        float plHz = 0, plDb = 0;
        bool haveDcs = false;
        unsigned dcsCode = 0;
        bool dcsInverted = false;
        float dcsDb = 0;
        // Empty if not known
        std::string node;
        // For the greeting: the block that {greeting.status} says (ex: 
        // "greeting.unregistered", empty for none), the ping time (-1: none) 
        // and the CODEC (its value.codec.* block: "slin16", "ulaw"...; empty 
        // if not known)
        std::string status;
        int pingMs = -1;
        std::string codec;
        // What the caller's node runs (see appName()) and the version that it 
        // reports to the stats server; empty if not known
        std::string app;
        std::string appVersion;
    };

    /** A rule of the "apps" list: a version that matches is that software. */
    struct App {
        std::string match;
        std::string name;
    };

    struct Piece {
        // LEVEL_AUDIO: a sound file for the level (level is its number, 0-6)
        enum Kind { TEXT, AUDIO, PAUSE, LEVEL_AUDIO };
        Kind kind = TEXT;
        std::string text;
        unsigned ms = 0;
        int level = -1;
    };

    static constexpr int LEVEL_WAY_TOO_HIGH = 5;
    static constexpr int LEVEL_CRITICALLY_HIGH = 6;
    static constexpr int LEVEL_NOTHING = 7;
    static constexpr int LEVEL_COUNT = 8;
    // The pause between the speech and the recording unless gapMs says
    static constexpr unsigned DEFAULT_GAP_MS = 0;

    // The longest piece of text that goes into one TTS request
    static constexpr unsigned MAX_TEXT_LEN = 230;

    ParrotSummary();

    /**
     * Applies a configuration document on top of the built-in one. If anything 
     * is wrong then nothing changes and err says what.
     */
    bool load(const std::string& json, std::string& err);

    /** The same from a file, which is remembered so that it can be reloaded. */
    bool loadFile(const std::string& path, std::string& err);

    /**
     * Loads the file again if it has changed since it was loaded.
     * @returns True if it was loaded. err is set if that didn't work (in that 
     * case what was loaded before is still in use).
     */
    bool reloadIfChanged(std::string& err);

    void setSeed(unsigned seed) { _rng.seed(seed); }

    /**
     * Sound files for the levels: {level_audio} (and the "nothing heard" case)
     * becomes a LEVEL_AUDIO piece when this says there is a file for the level
     * number (see levelNumber); otherwise {level_audio} is the spoken {level}.
     */
    void setLevelAudio(std::function<bool(int)> haveFile) { _haveLevelAudio = haveFile; }

    /** The level number (0 nothing, 1 very low, 2 low, 3 good, 4 high, 5 
        critically high (and very high on the five-level scale), 6 way, way too
        high) of a category, or -1. */
    static int levelNumber(int category);

    /** 
     * The pieces to play for a recording. 
     * @param levelAudio False: no sound files for the levels (their words instead).
     */
    std::vector<Piece> build(const Values& values, bool levelAudio = true);

    /**
     * The words of a block (ex: "greeting"), for things said outside the 
     * summary. Pauses and audio are left out. Empty if it says nothing.
     */
    std::string say(const std::string& block, const Values& values);

    /**
     * Changes a built-in block (the file can still change it). Used for the 
     * settings that predate the file, ex: AMP_PARROT_PING_TEXT. 
     * @returns false (and why) if the text has a mistake: nothing changes.
     */
    bool setDefaultBlock(const std::string& name, const std::string& text, std::string& err);

    /** All of the text, as one string (for the log and tests). */
    static std::string text(const std::vector<Piece>& pieces);

    /** Turns a level (dBFS: the peak or the average) into the category (see 
        Values): four thresholds for five levels, six for seven. */
    static int levelCategory(int peakDb, const std::vector<int>& thresholds);

    /** "minus 12db", "less than minus 40db" or "0db". */
    static std::string spokenDb(float db);

    /** 
     * Everything that is said, built-in blocks and all, as a summary file 
     * ({"gapMs", "summary", "blocks"}): what a translation is made from.
     */
    std::string toJson() const;

    /**
     * The name of the software that reports a version (ex: "hamvoip-1.7.1-01/22/2022"
     * is "HamVoIP", "3.10.9" is "ASL3"), from the file's "apps" and then the 
     * built-in ones. Empty if none of them matches.
     */
    std::string appName(const std::string& version) const;

    /** The built-in "apps" rules. */
    static std::vector<App> defaultApps();

    /** The blocks (and "summary") that the file that was loaded has in it. */
    const std::set<std::string>& fileBlocks() const { return _fileBlocks; }

    /**
     * The blocks that another summary (ex: the English one) has and the file
     * loaded here doesn't: a translation needs all of them.
     */
    std::vector<std::string> missingFrom(const ParrotSummary& other) const;

private:

    using Blocks = std::map<std::string, std::vector<std::string>>;
    struct Item { Piece::Kind kind; std::string text; unsigned ms; int level = -1; };

    Blocks _defaults() const;
    static bool _check(const Blocks& blocks, std::string& err);
    static bool _parseDoc(const std::string& json, Blocks& blocks, unsigned& gapMs, 
        std::vector<App>& apps, std::string& err);

    bool _variable(const std::string& name, const Values& v, std::string& out) const;
    // A value.* block's first phrase with {n}, {whole}, {tenth} filled in
    std::string _valueText(const std::string& block, 
        const std::map<std::string, std::string>& vars) const;
    std::string _db(float db, bool below) const;
    void _renderBlock(const std::string& name, const Values& v, std::vector<Item>& out, 
        unsigned depth);
    void _renderText(const std::string& tmpl, const Values& v, std::vector<Item>& out, 
        unsigned depth, bool& failed);

    std::function<bool(int)> _haveLevelAudio;
    bool _levelAudioOff = false;    // (for one build)
    Blocks _defaultOverrides;
    Blocks _blocks;
    std::set<std::string> _fileBlocks;
    unsigned _gapMs = DEFAULT_GAP_MS;
    // The file's "apps" (the built-in ones are tried after them)
    std::vector<App> _apps;
    std::map<std::string, size_t> _last;
    std::mt19937 _rng;
    std::string _path;
    time_t _loadedMtime = 0;
};

    }
}
