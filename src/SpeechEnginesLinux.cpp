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

#include "SpeechEngines.h"

using namespace std;

namespace kc1fsz {
    namespace amp {

// The longest that a piece of speech may take to make, in seconds. Kanti Tiny needs about half
// as long as the speech lasts on a Raspberry Pi Zero 2 W: 20 s for a long, slow text.
static const unsigned MOST_SECONDS = 15, MOST_SECONDS_KANTI = 40;
// How fast Kanti Tiny speaks by itself (words a minute)
static const int KANTI_RATE = 210;
// ... how loud it is, whatever it says, and how many bytes come before its audio
static const double KANTI_LUFS = -19.3;
static const size_t KANTI_HEADER = 4;

static bool kantiStream(const SpeechService::Settings& s, const string& say, unsigned& rate, 
    double& lufs, const SpeechEngine::Sink& sink, string& err);

vector<SpeechEngine> engineList() {
    static const vector<SpeechEngine> list = {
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
        { "kanti", "Kanti Tiny", { { "en-us", "American" } }, { { "", "Standard" } }, KANTI_RATE, 50, false, kantiStream },
        { "dectalk", "DECtalk", 
            { { "en-us", "American" } },
            { { "p", "Perfect Paul" }, { "h", "Huge Harry" }, { "f", "Frail Frank" }, { "d", "Doctor Dennis" }, 
              { "b", "Beautiful Betty" }, { "u", "Uppity Ursula" }, { "r", "Rough Rita" }, { "w", "Whispering Wendy" }, 
              { "k", "Kit the Kid" } }, 300, 35, true }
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
static string kantiProgram() { return envOr("AMP_KANTI", "/usr/bin/amp-server-kanti"); }
static string dectalkDir() { return envOr("AMP_DECTALK_DIR", "/usr/local/lib/ampersand-dectalk"); }

bool engineAvailable(const string& engine) {
    auto runs = [](const string& f) { return access(f.c_str(), X_OK) == 0; };
    if (engine == "espeak")
        return runs(espeakProgram());
    // (TGSpeechBox gets its pronunciation from eSpeak NG's library)
    if (engine == "tgsb")
        return runs(tgsbProgram()) && runs(tgsbPacks());
    if (engine == "kanti")
        return runs(kantiProgram());
    return runs(dectalkDir() + "/say");
}

/** 
 * Runs a program (no shell) with something to read, and gets what it writes.
 * @param more Called with all of it so far whenever there is more. False stops the program.
 */
static bool runProgram(const vector<string>& args, const string& dir, const string& input, 
    unsigned seconds, string& output, string& err, const function<bool(const string&)>& more = nullptr) {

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
        const rlimit memory = { 256u << 20, 256u << 20 }, cpu = { seconds, seconds }, core = { 0, 0 };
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
    const auto due = chrono::steady_clock::now() + chrono::seconds(seconds);
    bool ok = false, stopped = false;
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
        if (more && !more(output)) {
            stopped = true;
            break;
        }
    }
    close(out[0]);
    if (!ok)
        kill(pid, SIGKILL);
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) { }
    if (stopped)
        err = "was stopped";
    else if (!ok)
        err = "took too long, or said too much";
    else if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        err = WIFEXITED(status) ? "failed (" + to_string(WEXITSTATUS(status)) + ")" : 
            "stopped (signal " + to_string(WTERMSIG(status)) + ")";
        ok = false;
    }
    return ok;
}

/** Its speed and pitch in % of its own; the pitch from half to twice that */
static vector<string> kantiArgs(const SpeechService::Settings& s) {
    return { kantiProgram(), to_string(lround(100.0 * s.rate / KANTI_RATE)), 
        to_string(lround(100.0 * pow(2.0, (s.pitch - 50) / 50.0))) };
}

static bool kantiStream(const SpeechService::Settings& s, const string& say, unsigned& rate, 
    double& lufs, const SpeechEngine::Sink& sink, string& err) {
    rate = 24000;
    // (a little less at another pitch)
    lufs = KANTI_LUFS - (s.pitch > 50 ? min(1.6, (s.pitch - 50) * 0.064) : min(0.5, (50 - s.pitch) * 0.02));
    string data;
    size_t from = KANTI_HEADER, total = 0;
    return runProgram(kantiArgs(s), "", SpeechService::spellLetters(say, SpeechService::Letters::KANTI), 
        MOST_SECONDS_KANTI, data, err, [&](const string& d) {
            if (d.size() < KANTI_HEADER)
                return true;
            total = 0;
            for (size_t i = 0; i < KANTI_HEADER; i++)
                total |= (size_t)(unsigned char)d[i] << (8 * i);
            vector<int16_t> pcm((d.size() - from) / 2);
            if (pcm.empty())
                return true;
            memcpy(pcm.data(), d.data() + from, pcm.size() * 2);
            from += pcm.size() * 2;
            return sink(pcm.data(), pcm.size(), total);
        });
}

bool engineSpeak(const SpeechService::Settings& s, const string& say, vector<int16_t>& pcm, 
    unsigned& rate, string& err) {

    vector<string> args;
    string dir, input;
    bool wav = true;
    size_t from = 0;
    if (s.engine == "espeak") {
        args = { espeakProgram(), "-b", "1", "-v", s.accent + (s.voice.empty() ? "" : "+" + s.voice), 
            "-s", to_string(s.rate), "-p", to_string(min(s.pitch, 99)), "--stdin", "--stdout" };
        input = SpeechService::spellLetters(say, SpeechService::Letters::ESPEAK);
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
            "--pitch", to_string(s.pitch), "--text", SpeechService::spellLetters(say, SpeechService::Letters::ESPEAK) };
        if (boost)
            args.push_back("--rate-boost");
        if (!s.voice.empty()) {
            args.push_back("--voice");
            args.push_back(s.voice);
        }
        rate = 22050;
        wav = false;
    }
    else if (s.engine == "kanti") {
        args = kantiArgs(s);
        input = SpeechService::spellLetters(say, SpeechService::Letters::KANTI);
        rate = 24000;
        wav = false;
        from = KANTI_HEADER;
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
        // (after the settings of the page, so that these win)
        input += s.init;
        input += "[:phoneme arpabet speak on]" + SpeechService::spellLetters(say, SpeechService::Letters::DECTALK);
    }

    string data;
    if (!runProgram(args, dir, input, s.engine == "kanti" ? MOST_SECONDS_KANTI : MOST_SECONDS, data, err))
        return false;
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
    if (data.size() < from) {
        err = "didn't give any audio";
        return false;
    }
    pcm.resize((data.size() - from) / 2);
    memcpy(pcm.data(), data.data() + from, pcm.size() * 2);
    return true;
}

    }
}
