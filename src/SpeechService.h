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

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <nlohmann/json.hpp>

#include "Message.h"
#include "MessageConsumer.h"

namespace kc1fsz {

class Log;

    namespace amp {

/**
 * Speech for small computers: what the Bridge asks for (TTS_REQ) is
 * spoken by one of a few light engines, each a program of its own that is started
 * for every piece of speech, at a low priority and with limits on its time and 
 * memory, so that nothing that goes wrong in it reaches this program:
 *
 *   espeak   eSpeak NG (the espeak-ng package)          AMP_ESPEAK, /usr/bin/espeak-ng
 *   tgsb     TGSpeechBox (built with amp-server)        AMP_TGSB, /usr/bin/amp-server-tgsb,
 *            its language packs                         AMP_TGSB_PACKS, /usr/share/ampersand/amp-server/tgsb
 *   dectalk  DECtalk (only if it was installed)         AMP_DECTALK_DIR, /usr/local/lib/ampersand-dectalk
 *
 * On Windows there is one engine, in this program: 
 *
 *   sapi     The voices that are installed in Windows
 *
 * and on the Mac too:
 *
 *   mac      The voices that are installed in macOS (AVSpeechSynthesizer)
 */
class SpeechService : public MessageConsumer {
public:

    struct Settings {
        bool on = false;
        std::string engine = "espeak", accent = "en-gb", voice;
        // Words a minute (about), 0 to 100 (50: the voice's own), and dB from -23 LUFS
        int rate = 220, pitch = 50, level = 0;
        // How much quieter it is while someone talks (dB), and whether it waits until 
        // nobody does. (These, and what is said, are up to the Bridge.)
        int duck = 9;
        bool hold = false, all = true, messages = false;
        // The nodes behind the links too
        bool network = false;
        // "node", "call" or "both"
        std::string names = "node";
        // DECtalk's own commands, before everything it says (see cleanInit())
        std::string init;
    };

    /** @param out Gets the speech, from another thread (ex: a QueueConsumer) */
    SpeechService(Log& log, MessageConsumer& out);
    ~SpeechService();

    void start();
    void setSettings(const Settings& s);
    /** From the configuration ("speechEngine" and so on); what is wrong or missing gets its default */
    static Settings parse(const nlohmann::json& cfg);

    /** For the web page: [ { id, name, available, accents: [[value, name]...], voices: ... } ] */
    static nlohmann::json engines();

    /** 
     * What to speak with on the radio: these settings, or if their engine isn't installed, the first 
     * one that is, with its own accent, voice, speed and pitch (another engine's don't fit it).
     */
    static Settings usable(const Settings& s);

    /**
     * Speaks now, and waits for it (safe from any thread).
     * @param pcm48 48 kHz mono, at its loudness, without silence around it
     */
    static bool speak(const Settings& s, const std::string& text, std::vector<int16_t>& pcm48,
        std::string& err);

    static std::string wav48k(const std::vector<int16_t>& pcm48);

    /** What is left out: anything that an engine could take for a command, ex: DECtalk's [:...] */
    static std::string cleanText(const std::string& text);
    /** 
     * DECtalk commands for its voice, ex: "[:np][:dv ap 90 pr 180]". Only the ones that 
     * change how it speaks are kept (others could write files, or never end).
     */
    static std::string cleanInit(const std::string& init) { std::string err; return _init(init, err); }
    /** @returns What is wrong with them, empty if nothing is */
    static std::string checkInit(const std::string& init) { std::string err; _init(init, err); return err; }
    /** Call signs that are written as one word, spelled: "de W6EK" is "de W 6 E K" */
    static std::string spellCalls(const std::string& text);
    /** 
     * The letters of what is spelled (ex: "K A 1 A B C"; not the one in "a dog") as the 
     * engine needs them to say their names, whatever is next to them.
     * @param letters For DECtalk they are phonemes, for SAPI they get its <spell>, and for
     * eSpeak NG (and the Mac's English voices) only A is changed
     */
    enum class Letters { ESPEAK, DECTALK, SAPI };
    static std::string spellLetters(const std::string& text, Letters letters);

    // ----- MessageConsumer ----------------------------------------------------

    void consume(const Message& msg) override;

private:

    static std::string _init(const std::string& init, std::string& err);
    void _loop();
    void _end(const Message& req);

    Log& _log;
    MessageConsumer& _out;
    std::mutex _mutex;
    std::condition_variable _wake;
    std::deque<MessageCarrier> _queue;
    Settings _settings;
    bool _stop = false;
    std::thread _thread;
};

    }
}
