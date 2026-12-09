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
#include <sys/stat.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <set>
#include <sstream>

#include <nlohmann/json.hpp>

#include "ParrotSummary.h"

using namespace std;
using json = nlohmann::json;

namespace kc1fsz {
    namespace amp {

// The level categories (see Values::levelCategory). 0-4 are the five-level scale
// (four thresholds); the seven-level one (six thresholds) adds 5-7.
static const char* CATEGORIES[ParrotSummary::LEVEL_COUNT] = { "veryHigh", "high", "good", "low", 
    "veryLow", "wayTooHigh", "criticallyHigh", "nothing" };
static const char* CATEGORY_NAMES[ParrotSummary::LEVEL_COUNT] = { "very high", "high", "good", "low", 
    "very low", "way, way too high", "critically high", "nothing" };

// The values that can be used in a template
static const char* VARIABLES[] = { "peak_db", "average_db", "level_name", "pl_hz", "pl_db", 
    "dcs_code", "dcs_inverted", "dcs_db", "node", "ping_ms", "codec" };

// The blocks that {greeting.status} can be
static const char* STATUS_BLOCKS[] = { "greeting.appAuthenticated", "greeting.appNotAuthenticated",
    "greeting.unregistered", "greeting.ping", "greeting.unreachable", "greeting.testFailed" };

static bool isVariable(const string& n) {
    for (const char* v : VARIABLES)
        if (n == v)
            return true;
    return false;
}

static bool isReserved(const string& n) {
    return n == "audio" || n == "pause" || n == "level" || n == "level_audio" || 
        n == "greeting.status" || isVariable(n);
}

ParrotSummary::ParrotSummary() 
:   _blocks(_defaults()),
    _rng(random_device()()) {
}

// What the parrot has always said (without the word "Playback")
ParrotSummary::Blocks ParrotSummary::_defaults() const {
    Blocks b;
    // The greeting: the first part when the call comes up, the rest once the
    // network test is done
    b["greeting.connected"] = { "Parrot connected. Stand by." };
    b["greeting"] = { "{greeting.status} {greeting.codec} {greeting.ready}" };
    b["greeting.appAuthenticated"] = { "App user authenticated." };
    b["greeting.appNotAuthenticated"] = { "App user not authenticated." };
    b["greeting.unregistered"] = { "Node is unregistered." };
    b["greeting.ping"] = { "Network test succeeded. Ping time {ping_ms} milliseconds." };
    b["greeting.unreachable"] = { "Your node is unreachable." };
    // The network test couldn't be done (ex: the node's address couldn't be
    // looked up, or the test took too long)
    b["greeting.testFailed"] = { "Network test could not be completed." };
    b["greeting.codec"] = { "CODEC is {codec}." };
    b["greeting.ready"] = { "Ready to record." };
    b["summary"] = { "{measurements} {level} {tone} {audio}" };
    b["measurements"] = { "{peak}, {average}." };
    b["peak"] = { "Peak is {peak_db}" };
    b["average"] = { "Average is {average_db}" };
    b["level.veryHigh"] = { "Level is very high." };
    b["level.high"] = { "Level is high." };
    b["level.good"] = { "Level is good." };
    b["level.low"] = { "Level is low." };
    b["level.veryLow"] = { "Level is very low." };
    b["level.wayTooHigh"] = { "Level is way, way too high." };
    b["level.criticallyHigh"] = { "Level is critically high." };
    // Said instead of everything else (and the recording isn't played) when 
    // there was nothing to hear (below the lowest of six thresholds)
    b["level.nothing"] = { "Sorry, I didn't hear anything." };
    b["tone"] = { "{pl} {dcs}" };
    b["pl"] = { "PL tone detected, {pl_hz} hertz, at {pl_db}." };
    b["dcs"] = { "DCS code detected, {dcs_code}{dcs_inverted}, at {dcs_db}." };
    for (const auto& o : _defaultOverrides)
        b[o.first] = o.second;
    return b;
}

// ----- Reading and checking the configuration ----------------------------------

namespace {

// One thing in a template: text, or a {name}
struct Token {
    bool isName;
    string text;
};

// @returns False if the braces don't match up
bool tokenize(const string& t, vector<Token>& out, string& err) {
    string cur;
    for (size_t i = 0; i < t.size(); i++) {
        const char c = t[i];
        if (c == '{') {
            if (i + 1 < t.size() && t[i + 1] == '{') {
                cur += '{';
                i++;
            } else {
                const size_t end = t.find('}', i);
                if (end == string::npos) {
                    err = "a { has no }";
                    return false;
                }
                if (!cur.empty()) {
                    out.push_back({ false, cur });
                    cur.clear();
                }
                const string name = t.substr(i + 1, end - i - 1);
                if (name.empty() || name.find('{') != string::npos) {
                    err = "bad {name}";
                    return false;
                }
                out.push_back({ true, name });
                i = end;
            }
        } else if (c == '}') {
            if (i + 1 < t.size() && t[i + 1] == '}') {
                cur += '}';
                i++;
            } else {
                err = "a } has no {";
                return false;
            }
        } else {
            cur += c;
        }
    }
    if (!cur.empty())
        out.push_back({ false, cur });
    return true;
}

// pause or pause:ms
bool parsePause(const string& name, unsigned& ms, bool& hasMs) {
    hasMs = false;
    if (name == "pause")
        return true;
    if (name.rfind("pause:", 0) != 0)
        return false;
    const string n = name.substr(6);
    if (n.empty() || n.find_first_not_of("0123456789") != string::npos || n.size() > 5)
        return false;
    ms = (unsigned)atoi(n.c_str());
    hasMs = true;
    return ms <= 10000;
}

}

bool ParrotSummary::_check(const Blocks& blocks, string& err) {

    if (blocks.find("summary") == blocks.end()) {
        err = "there is no summary";
        return false;
    }
    // Which blocks each block uses (for finding loops)
    map<string, set<string>> uses;
    for (const auto& b : blocks) {
        for (const string& alt : b.second) {
            vector<Token> toks;
            string e;
            if (!tokenize(alt, toks, e)) {
                err = "\"" + b.first + "\": " + e + " in \"" + alt + "\"";
                return false;
            }
            for (const Token& t : toks) {
                if (!t.isName)
                    continue;
                unsigned ms;
                bool hasMs;
                if (t.text.rfind("pause", 0) == 0) {
                    if (!parsePause(t.text, ms, hasMs)) {
                        err = "\"" + b.first + "\": {" + t.text + "} isn't {pause} or {pause:milliseconds up to 10000}";
                        return false;
                    }
                } else if (t.text == "audio" || isVariable(t.text)) {
                } else if (t.text == "level" || t.text == "level_audio") {
                    for (const char* c : CATEGORIES)
                        uses[b.first].insert(string("level.") + c);
                } else if (t.text == "greeting.status") {
                    for (const char* s : STATUS_BLOCKS)
                        uses[b.first].insert(s);
                } else if (blocks.find(t.text) != blocks.end()) {
                    uses[b.first].insert(t.text);
                } else {
                    err = "\"" + b.first + "\": there is nothing called {" + t.text + "}";
                    return false;
                }
            }
        }
    }
    // A block can't use itself, even through others
    for (const auto& b : blocks) {
        set<string> seen;
        vector<string> todo(uses[b.first].begin(), uses[b.first].end());
        while (!todo.empty()) {
            const string n = todo.back();
            todo.pop_back();
            if (n == b.first) {
                err = "\"" + b.first + "\" uses itself";
                return false;
            }
            if (!seen.insert(n).second)
                continue;
            for (const string& m : uses[n])
                todo.push_back(m);
        }
    }
    return true;
}

bool ParrotSummary::_parseDoc(const string& text, Blocks& blocks, unsigned& gapMs, string& err) {

    json doc;
    try {
        doc = json::parse(text);
    } catch (json::exception& ex) {
        err = string("not valid JSON: ") + ex.what();
        return false;
    }
    if (!doc.is_object()) {
        err = "it should be a JSON object";
        return false;
    }
    auto alternatives = [&](const json& v, const string& what, vector<string>& out) {
        if (v.is_string()) {
            out.push_back(v.get<string>());
        } else if (v.is_array() && !v.empty()) {
            for (const json& s : v) {
                if (!s.is_string()) {
                    err = what + " should be text or a list of text";
                    return false;
                }
                out.push_back(s.get<string>());
            }
        } else {
            err = what + " should be text or a list of text";
            return false;
        }
        return true;
    };
    for (auto it = doc.begin(); it != doc.end(); ++it) {
        if (it.key() == "gapMs") {
            if (!it.value().is_number_integer() || it.value().get<int>() < 0 || 
                it.value().get<int>() > 10000) {
                err = "gapMs should be a number from 0 to 10000";
                return false;
            }
            gapMs = it.value().get<unsigned>();
        } else if (it.key() == "summary") {
            vector<string> alts;
            if (!alternatives(it.value(), "\"summary\"", alts))
                return false;
            blocks["summary"] = alts;
        } else if (it.key() == "blocks") {
            if (!it.value().is_object()) {
                err = "\"blocks\" should be an object";
                return false;
            }
            for (auto b = it.value().begin(); b != it.value().end(); ++b) {
                const string& name = b.key();
                if (name.empty() || name.find_first_not_of(
                    "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-") != string::npos) {
                    err = "\"" + name + "\" isn't a good name for a block (letters, digits, _ . -)";
                    return false;
                }
                if (isReserved(name)) {
                    err = "\"" + name + "\" can't be the name of a block";
                    return false;
                }
                vector<string> alts;
                if (!alternatives(b.value(), "\"" + name + "\"", alts))
                    return false;
                blocks[name] = alts;
            }
        } else {
            err = "\"" + it.key() + "\" isn't a setting (they are gapMs, summary and blocks)";
            return false;
        }
    }
    return true;
}

bool ParrotSummary::load(const string& text, string& err) {
    Blocks blocks = _defaults();
    unsigned gapMs = DEFAULT_GAP_MS;
    if (!_parseDoc(text, blocks, gapMs, err))
        return false;
    if (!_check(blocks, err))
        return false;
    _blocks = blocks;
    _gapMs = gapMs;
    _last.clear();
    return true;
}

bool ParrotSummary::loadFile(const string& path, string& err) {
    _path = path;
    struct stat st;
    if (stat(path.c_str(), &st) != 0) {
        err = "can't read " + path;
        _loadedMtime = 0;
        return false;
    }
    _loadedMtime = st.st_mtime;
    ifstream f(path);
    if (!f.is_open()) {
        err = "can't read " + path;
        return false;
    }
    stringstream ss;
    ss << f.rdbuf();
    return load(ss.str(), err);
}

bool ParrotSummary::reloadIfChanged(string& err) {
    if (_path.empty())
        return false;
    struct stat st;
    if (stat(_path.c_str(), &st) != 0 || st.st_mtime == _loadedMtime)
        return false;
    return loadFile(_path, err);
}

// ----- Building the summary -----------------------------------------------------

string ParrotSummary::spokenDb(float db) {
    const int v = (int)lround(db);
    char b[64];
    if (v < -40)
        return "less than minus 40db";
    if (v < 0) {
        snprintf(b, sizeof(b), "minus %ddb", -v);
        return b;
    }
    return "0db";
}

// For a tone, which can be quieter than that and is still worth reporting
static string spokenToneDb(float db) {
    const int v = (int)lround(db);
    char b[64];
    if (v < 0) {
        snprintf(b, sizeof(b), "minus %ddb", -v);
        return b;
    }
    return "0db";
}

static string spaced(const string& s) {
    string r;
    for (char c : s) {
        if (!r.empty())
            r += ' ';
        r += c;
    }
    return r;
}

int ParrotSummary::levelCategory(int peakDb, const vector<int>& t) {
    // Seven levels: way too high, critically high, high, good, low, very low, nothing
    if (t.size() >= 6) {
        if (peakDb >= t.at(0)) return LEVEL_WAY_TOO_HIGH;
        if (peakDb >= t.at(1)) return LEVEL_CRITICALLY_HIGH;
        if (peakDb >= t.at(2)) return 1;
        if (peakDb >= t.at(3)) return 2;
        if (peakDb >= t.at(4)) return 3;
        if (peakDb >= t.at(5)) return 4;
        return LEVEL_NOTHING;
    }
    if (t.size() < 4)
        return -1;
    if (peakDb >= t.at(0)) return 0;
    if (peakDb >= t.at(1)) return 1;
    if (peakDb >= t.at(2)) return 2;
    if (peakDb >= t.at(3)) return 3;
    return 4;
}

bool ParrotSummary::_variable(const string& name, const Values& v, string& out) const {
    char b[64];
    if (name == "peak_db") {
        out = spokenDb(v.peakDb);
    } else if (name == "average_db") {
        out = spokenDb(v.averageDb);
    } else if (name == "level_name") {
        if (v.levelCategory < 0 || v.levelCategory >= LEVEL_COUNT)
            return false;
        out = CATEGORY_NAMES[v.levelCategory];
    } else if (name == "pl_hz") {
        if (!v.havePl)
            return false;
        const int hz10 = (int)lround(v.plHz * 10.0f);
        snprintf(b, sizeof(b), "%d point %d", hz10 / 10, hz10 % 10);
        out = b;
    } else if (name == "pl_db") {
        if (!v.havePl)
            return false;
        out = spokenToneDb(v.plDb);
    } else if (name == "dcs_code") {
        if (!v.haveDcs)
            return false;
        snprintf(b, sizeof(b), "%03o", v.dcsCode);
        out = spaced(b);
    } else if (name == "dcs_inverted") {
        if (!v.haveDcs)
            return false;
        out = v.dcsInverted ? ", inverted" : "";
    } else if (name == "dcs_db") {
        if (!v.haveDcs)
            return false;
        out = spokenToneDb(v.dcsDb);
    } else if (name == "node") {
        if (v.node.empty())
            return false;
        out = spaced(v.node);
    } else if (name == "ping_ms") {
        if (v.pingMs < 0)
            return false;
        out = to_string(v.pingMs);
    } else if (name == "codec") {
        if (v.codec.empty())
            return false;
        out = v.codec;
    } else {
        return false;
    }
    return true;
}

void ParrotSummary::_renderBlock(const string& name, const Values& v, vector<Item>& out, 
    unsigned depth) {
    auto it = _blocks.find(name);
    if (it == _blocks.end() || depth > 8)
        return;
    const vector<string>& alts = it->second;
    // A random one, but not the same as last time
    size_t ix = 0;
    if (alts.size() > 1) {
        ix = _rng() % alts.size();
        auto last = _last.find(name);
        if (last != _last.end() && last->second == ix)
            ix = (ix + 1 + _rng() % (alts.size() - 1)) % alts.size();
    }
    _last[name] = ix;
    vector<Item> tmp;
    bool failed = false;
    _renderText(alts[ix], v, tmp, depth + 1, failed);
    // A phrase that needs something that isn't there says nothing
    if (!failed)
        out.insert(out.end(), tmp.begin(), tmp.end());
}

void ParrotSummary::_renderText(const string& tmpl, const Values& v, vector<Item>& out, 
    unsigned depth, bool& failed) {
    vector<Token> toks;
    string err;
    if (!tokenize(tmpl, toks, err)) {
        failed = true;
        return;
    }
    for (const Token& t : toks) {
        if (!t.isName) {
            out.push_back({ Piece::TEXT, t.text, 0 });
        } else if (t.text == "audio") {
            out.push_back({ Piece::AUDIO, "", 0 });
        } else if (t.text.rfind("pause", 0) == 0) {
            unsigned ms = _gapMs;
            bool hasMs;
            parsePause(t.text, ms, hasMs);
            out.push_back({ Piece::PAUSE, "", ms });
        } else if (t.text == "level_audio" && _haveLevelAudio && 
            _haveLevelAudio(levelNumber(v.levelCategory))) {
            Item it = { Piece::LEVEL_AUDIO, "", 0 };
            it.level = levelNumber(v.levelCategory);
            out.push_back(it);
        } else if (t.text == "level" || t.text == "level_audio") {
            if (v.levelCategory >= 0 && v.levelCategory < LEVEL_COUNT)
                _renderBlock(string("level.") + CATEGORIES[v.levelCategory], v, out, depth);
        } else if (t.text == "greeting.status") {
            if (!v.status.empty())
                _renderBlock(v.status, v, out, depth);
        } else if (isVariable(t.text)) {
            string s;
            if (_variable(t.text, v, s))
                out.push_back({ Piece::TEXT, s, 0 });
            else
                failed = true;
        } else {
            _renderBlock(t.text, v, out, depth);
        }
    }
}

// One space between words, none at the ends
static string tidy(const string& s) {
    string r;
    bool space = false;
    for (char c : s) {
        if (isspace((unsigned char)c)) {
            space = !r.empty();
        } else {
            if (space)
                r += ' ';
            space = false;
            r += c;
        }
    }
    return r;
}

// Splits text that is too long for one TTS request, at the end of a sentence if it can
static void splitText(const string& s, unsigned maxLen, vector<string>& out) {
    string rest = s;
    while (rest.length() > maxLen) {
        size_t cut = string::npos;
        for (const char* seps : { ".!?", ",;:", " " }) {
            const size_t p = rest.find_last_of(seps, maxLen - 1);
            if (p != string::npos && p > maxLen / 3) {
                cut = p + 1;
                break;
            }
        }
        if (cut == string::npos)
            cut = maxLen;
        out.push_back(tidy(rest.substr(0, cut)));
        rest = tidy(rest.substr(cut));
    }
    if (!rest.empty())
        out.push_back(rest);
}

string ParrotSummary::say(const string& block, const Values& values) {
    vector<Item> items;
    _renderBlock(block, values, items, 0);
    string s;
    for (const Item& i : items)
        if (i.kind == Piece::TEXT)
            s += i.text;
    return tidy(s);
}

bool ParrotSummary::setDefaultBlock(const string& name, const string& text, string& err) {
    Blocks overrides = _defaultOverrides;
    overrides[name] = { text };
    std::swap(overrides, _defaultOverrides);
    // The built-in blocks with it, then the file again on top
    Blocks blocks = _defaults();
    if (!_check(blocks, err)) {
        std::swap(overrides, _defaultOverrides);
        return false;
    }
    string e;
    if (_path.empty()) {
        _blocks = blocks;
        _last.clear();
    } else if (!loadFile(_path, e)) {
        // (the file has a mistake: what was loaded before stays, with this)
        _blocks[name] = { text };
    }
    return true;
}

vector<ParrotSummary::Piece> ParrotSummary::build(const Values& values) {

    vector<Item> items;
    // Nothing to hear: only that is said (or its sound file played), and there
    // is no recording to play
    if (values.levelCategory == LEVEL_NOTHING && _haveLevelAudio && _haveLevelAudio(0)) {
        Item it = { Piece::LEVEL_AUDIO, "", 0 };
        it.level = 0;
        items.push_back(it);
    } else if (values.levelCategory == LEVEL_NOTHING)
        _renderBlock("level.nothing", values, items, 0);
    else
        _renderBlock("summary", values, items, 0);
    const bool nothing = values.levelCategory == LEVEL_NOTHING;

    // Text between the audio and the pauses
    vector<Piece> pieces;
    string cur;
    auto flush = [&]() {
        const string t = tidy(cur);
        cur.clear();
        if (t.empty())
            return;
        vector<string> parts;
        splitText(t, MAX_TEXT_LEN, parts);
        for (const string& p : parts) {
            Piece x;
            x.kind = Piece::TEXT;
            x.text = p;
            pieces.push_back(x);
        }
    };
    bool haveAudio = false;
    for (const Item& i : items) {
        if (i.kind == Piece::TEXT) {
            cur += i.text;
        } else {
            flush();
            Piece x;
            x.kind = i.kind;
            x.ms = i.ms;
            x.level = i.level;
            pieces.push_back(x);
            if (i.kind == Piece::AUDIO)
                haveAudio = true;
        }
    }
    flush();
    // The recording is played at the end unless the template puts it somewhere
    // (or there was nothing to hear: it isn't played at all)
    if (nothing) {
        pieces.erase(std::remove_if(pieces.begin(), pieces.end(), 
            [](const Piece& p) { return p.kind == Piece::AUDIO; }), pieces.end());
    } else if (!haveAudio) {
        Piece x;
        x.kind = Piece::AUDIO;
        pieces.push_back(x);
    }

    // A pause between the speech and the recording, unless there is one.
    // (A pause of no time isn't one.)
    vector<Piece> result;
    for (const Piece& p : pieces) {
        if (p.kind == Piece::PAUSE && p.ms == 0)
            continue;
        if (!result.empty() && _gapMs > 0) {
            const Piece::Kind prev = result.back().kind;
            // (a level's sound file counts as the parrot speaking)
            const bool prevSpeech = prev == Piece::TEXT || prev == Piece::LEVEL_AUDIO;
            const bool speech = p.kind == Piece::TEXT || p.kind == Piece::LEVEL_AUDIO;
            if ((prevSpeech && p.kind == Piece::AUDIO) || (prev == Piece::AUDIO && speech)) {
                Piece gap;
                gap.kind = Piece::PAUSE;
                gap.ms = _gapMs;
                result.push_back(gap);
            }
        }
        result.push_back(p);
    }
    return result;
}

string ParrotSummary::text(const vector<Piece>& pieces) {
    string r;
    for (const Piece& p : pieces) {
        string t;
        if (p.kind == Piece::TEXT)
            t = p.text;
        else if (p.kind == Piece::LEVEL_AUDIO)
            t = "[level " + to_string(p.level) + " sound]";
        else
            continue;
        if (!r.empty())
            r += ' ';
        r += t;
    }
    return r;
}

int ParrotSummary::levelNumber(int c) {
    switch (c) {
        case LEVEL_NOTHING: return 0;
        case 4: return 1;                       // very low
        case 3: return 2;                       // low
        case 2: return 3;                       // good
        case 1: return 4;                       // high
        case LEVEL_CRITICALLY_HIGH: return 5;
        case 0: return 5;                       // very high (five levels)
        case LEVEL_WAY_TOO_HIGH: return 6;
        default: return -1;
    }
}

    }
}
