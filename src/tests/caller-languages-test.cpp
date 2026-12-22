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
 *
 * Tests for the lookups behind the parrot's caller languages: a call sign's
 * country (from a country file in cty.dat's format) and the language table.
 * With PARROT_LANGUAGES_FILE (and CTY_FILE, a real country file) set, the 
 * table that the parrot ships is checked too.
 */
#include <fcntl.h>
#include <sys/stat.h>
#include <cstdio>
#include <ctime>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <atomic>
#include <chrono>
#include <set>
#include <string>

#include "kc1fsz-tools/Log.h"
#include "NullLog.h"
#include "NodeDatabase.h"
#include "CallCountries.h"
#include "CallerLanguages.h"
#include "ElevenLabsTTS.h"
#include <thread>

using namespace std;
using namespace kc1fsz;
using namespace kc1fsz::amp;

#define CHECK(cond) do { if (!(cond)) { \
    cout << "FAILED line " << __LINE__ << ": " #cond << endl; exit(1); } } while (0)

// A few countries, as in cty.dat (overrides and all)
static const char* CTY = R"(United States:            05:  08:  NA:   37.60:    91.87:     5.0:  K:
    AA,AB,AC,AD,AE,AF,AG,AI,AJ,AK,K,N,W,=4U1WB(5)[8],=AA0BY(3)[6],
    =KP4ZZ;
Hawaii:                   31:  61:  OC:   21.12:   157.48:    10.0:  KH6:
    AH6,AH7,KH6,KH7,NH6,NH7,WH6,WH7,=AC1WV,=K6KO;
Puerto Rico:              08:  11:  NA:   18.18:    66.55:     4.0:  KP4:
    KP3,KP4,NP3,NP4,WP3,WP4,=K1D,=N2LTE;
Canada:                   05:  09:  NA:   44.35:    78.75:     5.0:  VE:
    CF,CG,CJ,CK,VA,VB,VC,VE,VG,VX,VY9,XL,XM,CF2[4],CH2(2),
    VA2[4],VE2[4],VO1,VO2(2),VY2;
England:                  14:  27:  EU:   52.77:     1.47:     0.0:  G:
    2E,G,M;
Scotland:                 14:  27:  EU:   56.82:     4.18:     0.0:  GM:
    2A,2M,GM,GS,MA,MM,MS,=G0HCQ,=G0JCE;
Shetland Islands:         14:  27:  EU:   60.50:     1.50:     0.0:  *GM/s:
    =2M0BDR,=GM0AVR;
France:                   14:  27:  EU:   46.00:    -2.00:    -1.0:  F:
    F,HW,HX,HY,TH,TM,TO,TP,TQ,TV,TX;
Malta:                    15:  28:  EU:   35.88:   -14.42:    -1.0:  9H:
    9H;
Australia:                30:  59:  OC:  -23.70:  -132.33:   -10.0:  VK:
    AX,VI,VJ,VK,VL,AX4[55],VI4[55],=VK2BYF/P,
    =VK6NX/3,=VK6TX[55];
)";

static string countryOf(const CallCountries& c, const string& call) {
    CallCountries::Country k;
    return c.find(call, k) ? k.name : "-";
}

static string langOf(const CallerLanguages& l, const string& caller) {
    const CallerLanguages::Result r = l.find(caller);
    return r.tag.empty() ? r.language : r.language + " " + r.tag;
}

int main(int, const char**) {

    NullLog log;

    // ---- Which part of a call sign says where it's from
    CHECK(CallCountries::prefixPart("n2dyi") == "N2DYI");
    CHECK(CallCountries::prefixPart("N2DYI/P") == "N2DYI");
    CHECK(CallCountries::prefixPart("N2DYI/4") == "N2DYI");
    CHECK(CallCountries::prefixPart("N2DYI/MM") == "N2DYI");
    CHECK(CallCountries::prefixPart("F/N2DYI") == "F");
    CHECK(CallCountries::prefixPart("N2DYI/KH6") == "KH6");
    CHECK(CallCountries::prefixPart("N2DYI-L") == "N2DYI");
    CHECK(CallCountries::prefixPart("W1AW club station") == "W1AW");
    CHECK(CallCountries::prefixPart("") == "");
    CHECK(CallCountries::prefixPart("PARROT") == "");      // no digit: not a call sign
    CHECK(CallCountries::prefixPart("12345") == "");       // no letter
    CHECK(CallCountries::prefixPart(" E25LG") == "E25LG");     // as AllStarLink's list can have them
    CHECK(CallCountries::prefixPart("*NH2Y*") == "NH2Y");
    CHECK(CallCountries::prefixPart("AE7BF_BRONCO1") == "AE7BF");
    CHECK(CallCountries::prefixPart("N2D+YI") == "");

    // ---- Countries
    CallCountries cty(log);
    CHECK(!cty.loadText("nothing here"));
    CHECK(cty.loadText(CTY));
    CHECK(cty.size() == 10);
    CHECK(countryOf(cty, "N2DYI") == "United States");
    CHECK(countryOf(cty, "w1aw") == "United States");
    CHECK(countryOf(cty, "AA0BY") == "United States");
    CHECK(countryOf(cty, "KH6ABC") == "Hawaii");
    CHECK(countryOf(cty, "K6KO") == "Hawaii");             // a call of its own
    CHECK(countryOf(cty, "KP4ABC") == "Puerto Rico");      // longest prefix
    CHECK(countryOf(cty, "KP4ZZ") == "United States");     // a call of its own beats the prefix
    CHECK(countryOf(cty, "N2LTE") == "Puerto Rico");
    CHECK(countryOf(cty, "VE2ABC") == "Canada");           // VE2[4]: the override isn't part of it
    CHECK(countryOf(cty, "VA3XYZ") == "Canada");
    CHECK(countryOf(cty, "G4ABC") == "England");
    CHECK(countryOf(cty, "M0ABC") == "England");
    CHECK(countryOf(cty, "2E0ABC") == "England");
    CHECK(countryOf(cty, "GM4ABC") == "Scotland");
    CHECK(countryOf(cty, "MM0ABC") == "Scotland");
    CHECK(countryOf(cty, "2M0ABC") == "Scotland");
    CHECK(countryOf(cty, "G0HCQ") == "Scotland");
    CHECK(countryOf(cty, "GM0AVR") == "Shetland Islands");
    CHECK(countryOf(cty, "F6ABC") == "France");
    CHECK(countryOf(cty, "9H1ABC") == "Malta");
    CHECK(countryOf(cty, "VK2ABC") == "Australia");
    CHECK(countryOf(cty, "VK2BYF/P") == "Australia");      // a call with its /P in the list
    CHECK(countryOf(cty, "F/N2DYI") == "France");          // portable
    CHECK(countryOf(cty, "N2DYI/KH6") == "Hawaii");
    CHECK(countryOf(cty, "N2DYI/P") == "United States");
    CHECK(countryOf(cty, "ZZ9ZZ") == "-");
    CHECK(countryOf(cty, "") == "-");
    {
        CallCountries::Country k;
        CHECK(cty.find("GM0AVR", k) && k.prefix == "GM/s");   // (the '*' is dropped)
        CHECK(cty.find("VE3ABC", k) && k.prefix == "VE");
    }

    // ---- Node numbers' call signs
    const string dbPath = "/tmp/caller-languages-test-astdb.txt";
    {
        ofstream f(dbPath);
        f << "61057|N2DYI|Parrot test|Hamilton, NJ\n"
             "2000|F6ABC|Somewhere|Paris\n"
             "2001|VE2XYZ|Q|Montreal\n"
             "2002|ve3abc|lower case|Toronto\n"
             "2003|VK2ABC|A|Sydney\n"
             "2004|GM4ABC|S|Glasgow\n"
             "2005||no call|\n"
             "2006|ZZ9ZZ|unknown country|\n"
             "2007|9H1ABC|M|Valletta\n"
             "2008| F6XYZ |space|\n"
             "2009|*f6qqq*|stars|\n";
    }
    NodeDatabase nodes(log);
    CHECK(nodes.loadFile(dbPath));
    remove(dbPath.c_str());

    // ---- The language table
    CallerLanguages langs(log, &nodes, &cty);
    {
        // Without a table: English for everyone
        CHECK(langOf(langs, "61057") == "en");
        CHECK(langOf(langs, "2000") == "en");
        CHECK(langs.find("2000").country == "France");
        CHECK(langs.find("2000").why == "default");
    }
    string err;
    CHECK(!langs.loadText("{ nope", err) && !err.empty());
    CHECK(!langs.loadText(R"({"default": "english"})", err));
    CHECK(err.find("default") != string::npos);
    CHECK(!langs.loadText(R"({"countries": {"F": "f"}})", err));
    CHECK(!langs.loadText(R"({"countries": {"F": 3}})", err));
    CHECK(!langs.loadText(R"({"countries": ["F"]})", err));
    CHECK(langs.loadText(R"({
        "_comment": "ignored",
        "default": "en",
        "countries": { "France": "fr", "VK": "en [Australian accent]", "scotland": "EN  [Scottish accent] ",
                       "Canada": "en [Canadian accent]", "Malta": "en [Maltese accent]",
                       "Puerto Rico": "es" },
        "prefixes": { "VE2": "fr [Quebec French accent]", "va2": "fr [Quebec French accent]" },
        "calls": { "F6XYZ": "en", "n2dyi": "de" },
        "nodes": { "2003": "it" }
    })", err));
    CHECK(langOf(langs, "2000") == "fr");                              // F6ABC
    CHECK(langs.find("2000").why == "country");
    CHECK(langs.find("2000").call == "F6ABC");
    CHECK(langs.find("2000").countryPrefix == "F");
    CHECK(langOf(langs, "2001") == "fr [Quebec French accent]");       // VE2XYZ
    CHECK(langs.find("2001").why == "prefix VE2");
    CHECK(langOf(langs, "2002") == "en [Canadian accent]");            // ve3abc
    CHECK(langs.find("2002").call == "VE3ABC");
    CHECK(langOf(langs, "2003") == "it");                              // the node wins
    CHECK(langs.find("2003").why == "node");
    CHECK(langOf(langs, "2004") == "en [Scottish accent]");            // by name, any case
    CHECK(langOf(langs, "2005") == "en");                              // no call sign
    CHECK(langs.find("2005").why == "default");
    CHECK(langOf(langs, "2006") == "en");                              // country not known
    CHECK(langOf(langs, "2007") == "en [Maltese accent]");
    CHECK(langOf(langs, "2008") == "en");                              // " F6XYZ ": by its call
    CHECK(langs.find("2008").call == "F6XYZ");
    CHECK(langOf(langs, "2009") == "fr");
    CHECK(langs.find("2009").call == "F6QQQ");
    CHECK(langOf(langs, "99999") == "en");                             // not in the node list
    CHECK(langOf(langs, "61057") == "de");                             // by its call
    CHECK(langs.find("61057").why == "call");
    // Call signs (app users)
    CHECK(langOf(langs, "F6XYZ") == "en");
    CHECK(langOf(langs, "F6XYZ/P") == "en");
    CHECK(langOf(langs, "F6QQQ") == "fr");
    CHECK(langOf(langs, "vk2abc") == "en [Australian accent]");
    CHECK(langOf(langs, "VA2ABC") == "fr [Quebec French accent]");
    CHECK(langOf(langs, "KP4ABC") == "es");
    CHECK(langOf(langs, "N2DYI/P") == "de");
    CHECK(langOf(langs, "F/N2DYI") == "fr");
    CHECK(langOf(langs, "VE2ABC/VE3") == "en [Canadian accent]");      // in Ontario now
    CHECK(langs.describe("2000") == "2000: F6ABC, France (F): fr, by its country");
    CHECK(langs.describe("2001") == "2001: VE2XYZ, Canada (VE): fr [Quebec French accent], by prefix VE2");
    CHECK(langs.describe("F6QQQ") == "F6QQQ: France (F): fr, by its country");
    CHECK(langs.describe("2005") == "2005: no call sign: en, by default");
    CHECK(langs.describe("2006") == "2006: ZZ9ZZ, country not known: en, by default");
    // A bad table leaves the good one
    CHECK(!langs.loadText(R"({"default": "x"})", err));
    CHECK(langOf(langs, "2000") == "fr");

    // ---- What the speech can say
    CHECK(CallerLanguages::speaks({ "en", "fr" }, "fr"));
    CHECK(!CallerLanguages::speaks({ "en", "fr" }, "th"));
    CHECK(CallerLanguages::speaks({ "pt-br" }, "pt"));
    CHECK(CallerLanguages::speaks({ "pt" }, "pt-br"));
    CHECK(!CallerLanguages::speaks({}, "en"));
    {
        // Nothing said about it: anything goes
        CHECK(langs.find("2000").spoken == "fr");
        CHECK(langs.find("2000").fallback.empty());
        CHECK(langs.find("2001").spokenTag == "[Quebec French accent]");
        CHECK(langs.speechSummary() == "The speech's languages aren't checked");
        // Piper: English, without the tags
        langs.setSpeechLanguages("Piper", { "en" }, false);
        CallerLanguages::Result r = langs.find("2000");
        CHECK(r.language == "fr" && r.spoken == "en" && r.spokenTag.empty());
        CHECK(r.fallback == "Piper doesn't speak fr");
        CHECK(langs.describe("2000") == "2000: F6ABC, France (F): fr, by its country; spoken to in en (Piper doesn't speak fr)");
        r = langs.find("2003");     // it, by node
        CHECK(r.spoken == "en");
        r = langs.find("VK2ABC");
        CHECK(r.spoken == "en" && r.spokenTag.empty() && r.tag == "[Australian accent]" && r.fallback.empty());
        CHECK(langs.describe("VK2ABC") == "VK2ABC: Australia (VK): en [Australian accent], by its country; spoken to without the tag");
        CHECK(langs.speechSummary() == "Piper: 1 language: en");
        // ElevenLabs: its model's languages, with the tags
        langs.setSpeechLanguages("ElevenLabs (m)", { "en", "fr", "de" }, true);
        CHECK(langs.find("2000").spoken == "fr");
        CHECK(langs.find("2001").spoken == "fr" && langs.find("2001").spokenTag == "[Quebec French accent]");
        CHECK(langs.find("VK2ABC").spokenTag == "[Australian accent]");
        r = langs.find("2003");
        CHECK(r.spoken == "en" && r.fallback == "ElevenLabs (m) doesn't speak it");
        CHECK(langs.speechSummary() == "ElevenLabs (m): 3 languages: de, en, fr");
    }
    {
        // Asked for on a thread: English until they're known
        CallerLanguages l(log, &nodes, &cty);
        string e;
        CHECK(l.loadText(R"({"countries": {"France": "fr", "Australia": "en [Australian accent]"}})", e));
        std::atomic<int> calls { 0 };
        std::atomic<bool> answer { false };
        l.startSpeechLanguages("ElevenLabs (m)", [&](set<string>& langs, string& err) {
            calls++;
            while (!answer) this_thread::sleep_for(chrono::milliseconds(5));
            langs = { "en", "fr" };
            (void)err;
            return true;
        });
        CallerLanguages::Result r = l.find("2000");
        CHECK(r.spoken == "en" && r.fallback == "ElevenLabs (m)'s languages aren't known yet");
        CHECK(l.find("VK2ABC").spokenTag == "[Australian accent]");   // English is: the tag goes
        CHECK(l.speechSummary() == "ElevenLabs (m): its languages aren't known yet (everyone gets English)");
        answer = true;
        for (int i = 0; i < 200 && l.find("2000").spoken != "fr"; i++)
            this_thread::sleep_for(chrono::milliseconds(10));
        CHECK(l.find("2000").spoken == "fr");
        CHECK(calls == 1);
        l.stop();       // (doesn't wait out the day)
        // A fetch that fails: still English
        CallerLanguages l2(log, &nodes, &cty);
        CHECK(l2.loadText(R"({"countries": {"France": "fr"}})", e));
        l2.startSpeechLanguages("ElevenLabs (m)", [](set<string>&, string& err) { err = "HTTP 401"; return false; });
        this_thread::sleep_for(chrono::milliseconds(50));
        CHECK(l2.find("2000").spoken == "en");
    }

    // ---- ElevenLabs' list of models
    {
        set<string> got;
        string err;
        const string reply = R"J([
            {"model_id": "eleven_multilingual_v2", "languages": [{"language_id": "en", "name": "English"}]},
            {"model_id": "eleven_v4_turbo", "can_do_text_to_speech": true,
             "languages": [{"language_id": "en", "name": "English"}, {"language_id": "FR", "name": "French"},
                           {"language_id": "pt-br", "name": "Portuguese (Brazil)"}, {"name": "no id"}, 7]},
            {"model_id": "empty", "languages": []},
            "junk"])J";
        CHECK(ElevenLabsTTS::parseModelLanguages(reply, "eleven_v4_turbo", got, err));
        CHECK(got == set<string>({ "en", "fr", "pt-br" }));
        CHECK(ElevenLabsTTS::parseModelLanguages(reply, "eleven_multilingual_v2", got, err) && got.size() == 1);
        CHECK(!ElevenLabsTTS::parseModelLanguages(reply, "nope", got, err));
        CHECK(err == "the model nope isn't in the list of models");
        CHECK(!ElevenLabsTTS::parseModelLanguages(reply, "empty", got, err));
        CHECK(!ElevenLabsTTS::parseModelLanguages("{\"detail\": 1}", "x", got, err));
        CHECK(!ElevenLabsTTS::parseModelLanguages("not json", "x", got, err));
    }

    // ---- The file: re-read when it changes
    {
        const string path = "/tmp/caller-languages-test.json";
        { ofstream f(path); f << R"({"countries": {"France": "fr"}})"; }
        CallerLanguages l(log, &nodes, &cty);
        CHECK(l.setFile(path));
        CHECK(langOf(l, "2000") == "fr");
        { ofstream f(path); f << R"({"countries": {"France": "fr [Parisian accent]"}})"; }
        // (the time it was changed goes by seconds)
        struct timespec ts[2] = { { 0, UTIME_OMIT }, { time(nullptr) + 5, 0 } };
        utimensat(AT_FDCWD, path.c_str(), ts, 0);
        CHECK(langOf(l, "2000") == "fr [Parisian accent]");
        { ofstream f(path); f << "{ broken"; }
        ts[1].tv_sec += 5;
        utimensat(AT_FDCWD, path.c_str(), ts, 0);
        CHECK(langOf(l, "2000") == "fr [Parisian accent]");           // the last good one
        remove(path.c_str());
        CHECK(langOf(l, "2000") == "fr [Parisian accent]");
    }

    // ---- The table that the parrot ships, with a real country file
    const char* shipped = getenv("PARROT_LANGUAGES_FILE");
    const char* realCty = getenv("CTY_FILE");
    if (shipped && realCty) {
        CallCountries real(log);
        CHECK(real.loadFile(realCty));
        CHECK(real.size() > 300);
        CallerLanguages l(log, &nodes, &real);
        CHECK(l.setFile(shipped));
        struct { const char* call; const char* want; } cases[] = {
            { "N2DYI", "en" }, { "KA1ABC", "en" }, { "AA1A", "en" }, { "KL7ABC", "en" }, { "KH6ABC", "en" },
            { "KP4ABC", "es [Puerto Rican accent]" },
            { "VE3ABC", "en [Canadian accent]" }, { "VA3ABC", "en [Canadian accent]" }, 
            { "VO1ABC", "en [Canadian accent]" }, { "VY2ABC", "en [Canadian accent]" },
            { "VE2ABC", "fr [Quebec French accent]" }, { "VA2ABC", "fr [Quebec French accent]" },
            { "F6ABC", "fr" }, { "G4ABC", "en [British accent]" }, { "M0ABC", "en [British accent]" },
            { "2E0ABC", "en [British accent]" }, { "2E1ABC", "en [British accent]" },
            { "GM4ABC", "en [Scottish accent]" }, { "MM0ABC", "en [Scottish accent]" },
            { "GW4ABC", "en [Welsh accent]" }, { "GI4ABC", "en [Northern Irish accent]" },
            { "EI2ABC", "en [Irish accent]" }, { "9H1ABC", "en [Maltese accent]" },
            { "VK2ABC", "en [Australian accent]" }, { "ZL1ABC", "en [New Zealand accent]" },
            { "ZS6ABC", "en [South African accent]" }, { "DL1ABC", "de" }, { "OE1ABC", "de [Austrian accent]" },
            { "HB9ABC", "de [Swiss German accent]" }, { "I1ABC", "it" }, { "EA4ABC", "es [Spanish accent]" },
            { "XE1ABC", "es [Mexican accent]" }, { "PY2ABC", "pt [Brazilian accent]" },
            { "CT1ABC", "pt [European Portuguese accent]" }, { "JA1ABC", "ja" }, { "PA3ABC", "nl" },
            { "ON4ABC", "nl [Flemish accent]" }, { "SM5ABC", "sv" }, { "LA1ABC", "no" }, { "OZ1ABC", "da" },
            { "OH2ABC", "fi" }, { "SP5ABC", "pl" }, { "OK1ABC", "cs" }, { "UA3ABC", "ru" }, { "UR5ABC", "uk" },
            { "4X1ABC", "he" }, { "BV2ABC", "zh [Taiwanese accent]" }, { "HL1ABC", "ko" },
            { "VU2ABC", "en [Indian accent]" }, { "6Y5ABC", "en [Jamaican accent]" },
            { "Q1ABC", "en" },
        };
        for (const auto& c : cases) {
            const string got = langOf(l, c.call);
            if (got != c.want) {
                cout << "FAILED " << c.call << ": " << got << " (want " << c.want << ")" << endl;
                exit(1);
            }
        }
        cout << "The shipped table: " << sizeof(cases) / sizeof(cases[0]) << " call signs checked" << endl;
    }

    cout << "All caller language tests passed" << endl;
    return 0;
}
