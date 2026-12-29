/*
 The speech engines behind SpeechService: that they speak, at the speed, pitch and loudness
 that was asked for, and what happens when one is missing, hangs, crashes or says nothing.
 */
#include <sys/stat.h>

#include <chrono>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iostream>
#include <mutex>
#include <thread>

#include "kc1fsz-tools/Log.h"

#include "Loudness.h"
#include "SpeechService.h"

using namespace std;
using namespace kc1fsz;
using namespace kc1fsz::amp;

static int failures = 0;
#define CHECK(c) do { if (!(c)) { cout << "FAIL line " << __LINE__ << ": " #c << endl; failures++; } } while (0)

struct Bus : public MessageConsumer {
    void consume(const Message& m) override {
        lock_guard<mutex> lock(mx);
        if (m.getType() == Message::Type::TTS_AUDIO) frames++;
        if (m.getType() == Message::Type::TTS_END) ends++, call = m.getDestCallId();
    }
    mutex mx;
    int frames = 0, ends = 0;
    unsigned call = 0;
};

static double sec(const vector<int16_t>& p) { return p.size() / 48000.0; }

static void script(const char* file, const char* text) {
    { ofstream f(file); f << "#!/bin/sh\n" << text << "\n"; }
    chmod(file, 0755);
}

int main(int, const char**) {
    typedef SpeechService S;
    using nlohmann::json;
    string err;
    const char* TEXT = "Node 5 5 5 5 3 connected. The time is ten forty five.";

    // Settings from the page, and what is wrong in them
    S::Settings d = S::parse(json::object());
    CHECK(!d.on && d.engine == "espeak" && d.accent == "en-gb" && d.voice == "" && d.rate == 220 && d.pitch == 50);
    d = S::parse(json{ { "speechEnable", "1" }, { "speechEngine", "tgsb" }, { "speechAccent", "en-gb; rm" }, 
        { "speechVoice", "p" }, { "speechRate", "9999" }, { "speechPitch", "x" }, { "speechLevel", "-99" } });
    CHECK(d.on && d.engine == "tgsb" && d.accent == "en-gb" && d.voice == "" && d.rate == 500 && d.pitch == 50 && d.level == -20);

    CHECK(S::cleanText("[:rate 600]a\nb<c>") == " :rate 600 a b c ");
    // DECtalk would say "comma"
    CHECK(S::cleanText("Command mode, W 6 E K, node 2 0 0 0,.") == "Command mode, W 6 E K, node 2 0 0 0.");
    CHECK(S::cleanText("from A, node 2,: hi, you") == "from A, node 2: hi, you");
    // DECtalk's own commands: only those for the voice, written out
    CHECK(S::cleanInit("[:np][:dv ap 90 pr 180] [:RA 200 :vol set 50]") == "[:np][:dv ap 90 pr 180][:rate 200][:volume set 50]");
    CHECK(S::checkInit("[:np][:dv ap 90, pr 180]") == "" && S::checkInit("  ") == "" && S::checkInit("") == "");
    for (const char* bad : { "[:log text on]", "[:lo text on]", "[:np :log text on]", "[:debug ffff]", "[:d ffff]", "[:error x]", 
        "[:dial 5551212]", "[:phoneme on]", "[:]", "[: np]", "[]", "[np]", "hello", "[:np", "[:dv ap [90]", "[:dv ap `90`]" }) {
        CHECK(S::checkInit(bad) != "");
        CHECK(S::cleanInit(bad) == "" || S::cleanInit(bad) == "[:np]");
    }
    CHECK(S::cleanInit("[:log text on][:nh]") == "[:nh]");
    CHECK(S::cleanInit(string(501, ' ')) == "" && S::checkInit(string(501, ' ')) != "");
    CHECK(S::parse(json{ { "speechInit", "[:nh][:log text on]" } }).init == "[:nh]" && S::parse(json::object()).init == "");
    // What DECtalk is given (a stand-in that keeps it)
    {
        mkdir("/tmp/speech-test-dectalk", 0755);
        script("/tmp/speech-test-dectalk/say", "cat > /tmp/speech-test-dectalk/in");
        setenv("AMP_DECTALK_DIR", "/tmp/speech-test-dectalk", 1);
        vector<int16_t> p;
        S::speak(S::parse(json{ { "speechEngine", "dectalk" }, { "speechPitch", "50" }, { "speechInit", "[:dv ap 90]" } }), "Hello", p, err);
        ifstream f("/tmp/speech-test-dectalk/in");
        string in;
        getline(f, in);
        CHECK(in == "[:np][:rate 300][:dv ap 90][:phoneme arpabet speak on]Hello");
        unsetenv("AMP_DECTALK_DIR");
    }
    string longText(999, 'a');
    CHECK(S::cleanText(longText + "\u00e9\u00e9") == longText);

    for (const string engine : { "espeak", "tgsb", "kanti" }) {
        S::Settings s;
        s.on = true;
        s.engine = engine;
        vector<int16_t> normal, fast, loud, again;
        const auto t0 = chrono::steady_clock::now();
        CHECK(S::speak(s, TEXT, normal, err));
        const int ms = chrono::duration_cast<chrono::milliseconds>(chrono::steady_clock::now() - t0).count();
        s.rate = 330;
        CHECK(S::speak(s, TEXT, fast, err));
        s.rate = 220;
        s.level = -10;
        CHECK(S::speak(s, TEXT, loud, err));
        const double l0 = Loudness::integrated48k(normal.data(), normal.size()), 
            l1 = Loudness::integrated48k(loud.data(), loud.size());
        cout << engine << ": " << sec(normal) << " s (" << 16 * 60 / sec(normal) << " words a minute), " << sec(fast) 
            << " s at 330, " << l0 << " and " << l1 << " LUFS, made in " << ms << " ms" << endl;
        CHECK(sec(normal) > 2 && sec(normal) < 7);
        CHECK(sec(fast) < sec(normal) * 0.85 && sec(fast) > sec(normal) * 0.5);
        CHECK(fabs(l0 + 23) < 1.5 && fabs(l1 + 33) < 1.5);
        // Every accent and voice there is
        for (const auto& e : S::engines())
            if (e["id"] == engine) {
                CHECK(e["available"] == true);
                for (const char* what : { "accents", "voices" })
                    for (const auto& v : e[what]) {
                        S::Settings t;
                        t.engine = engine;
                        (string(what) == "accents" ? t.accent : t.voice) = v[0];
                        const bool ok = S::speak(t, "Node connected.", again, err) && sec(again) > 0.4;
                        if (!ok) cout << engine << " " << v << ": " << err << endl;
                        CHECK(ok);
                    }
            }
    }

    // Kanti Tiny's pitch changes nothing else, and a long text is said to its end
    {
        S::Settings s;
        s.engine = "kanti";
        auto crossings = [](const vector<int16_t>& p) {
            // (of the sound below about 400 Hz: its pitch, more or less)
            double y = 0, z = 0, last = 0;
            int n = 0;
            for (int16_t v : p) {
                y += 0.05 * (v - y);
                z += 0.05 * (y - z);
                n += last < 0 && z >= 0;
                last = z;
            }
            return n / sec(p);
        };
        vector<int16_t> low, high, once, many;
        s.pitch = 20;
        CHECK(S::speak(s, TEXT, low, err));
        s.pitch = 80;
        CHECK(S::speak(s, TEXT, high, err));
        CHECK(fabs(sec(low) - sec(high)) < 0.15 && crossings(high) > crossings(low) * 1.3);
        const string one = "The net starts at eight this evening and all are welcome. ";
        string text;
        for (int i = 0; i < 12; i++)
            text += one;
        CHECK(S::speak(s, one, once, err) && S::speak(s, text, many, err));
        cout << "kanti: " << crossings(low) << " and " << crossings(high) << " crossings a second at pitch 20 and 80, " 
            << sec(once) << " s once, " << sec(many) << " s for 12 times" << endl;
        CHECK(sec(many) > 11 * sec(once));
    }

    // Speech that is played while the rest is still being made: the same as when it's made
    // first, at about the same loudness
    {
        S::Settings s;
        s.engine = "kanti";
        S::Timing t;
        for (int pitch : { 0, 25, 50, 75, 100 }) 
            for (const char* text : { TEXT, "Connected.", "Is anyone there tonight?" }) {
                s.pitch = pitch;
                vector<int16_t> whole, now;
                CHECK(S::speak(s, text, whole, err));
                CHECK(S::speakNow(s, text, 300, [&](const int16_t* p, size_t n) { now.insert(now.end(), p, p + n); return true; }, t, err));
                const double l = Loudness::integrated48k(now.data(), now.size());
                cout << "kanti, pitch " << pitch << ": " << l << " LUFS, started after " << t.startMs << " ms, all " 
                    << t.allMs << " ms, late " << t.lateMs << " ms" << endl;
                CHECK(fabs(l + 23) < 2.0 && t.lateMs == 0 && t.startMs >= 0 && t.startMs <= t.allMs);
                CHECK(fabs(sec(now) - 0.3 - sec(whole)) < 0.03);
                CHECK(count(now.begin(), now.begin() + 300 * 48, 0) == 300 * 48);
            }
        // Computers of all speeds (stand-ins): 3 s of tone, made at this many times the speed of speech. 
        // Nothing is ever missing, and a slow one starts later.
        const string real = getenv("AMP_KANTI") ? getenv("AMP_KANTI") : "";
        const char* SLOW = "/tmp/speech-test-slow.py";
        setenv("AMP_KANTI", SLOW, 1);
        int last = 0;
        for (const char* speed : { "4", "1.5", "0.8", "0.4" }) {
            {
                ofstream f(SLOW);
                f << "#!/usr/bin/python3\nimport sys,time,struct,math\nsys.stdin.read()\no=sys.stdout.buffer\nN=72000\no.write(struct.pack('<I',N))\n"
                    "for i in range(0,N,2400):\n"
                    " o.write(b''.join(struct.pack('<h',int(3000*math.sin(j*0.1))) for j in range(i,i+2400)));o.flush();time.sleep(0.1/" << speed << ")\n";
            }
            chmod(SLOW, 0755);
            vector<int16_t> now;
            CHECK(S::speakNow(s, "Hello", 300, [&](const int16_t* p, size_t n) { now.insert(now.end(), p, p + n); return true; }, t, err));
            cout << "made at " << speed << " times the speed: started after " << t.startMs << " ms of " << t.allMs << ", late " << t.lateMs << endl;
            CHECK(t.lateMs == 0 && t.startMs > last && fabs(sec(now) - 3.3) < 0.02);
            last = t.startMs;
        }
        // Stopped in the middle (the call has ended)
        int calls = 0;
        CHECK(!S::speakNow(s, "Hello", 300, [&](const int16_t*, size_t) { return ++calls < 3; }, t, err) && calls == 3 && err == "was stopped");
        script(SLOW, "exit 3");
        CHECK(!S::speakNow(s, "Hello", 300, [&](const int16_t*, size_t) { return true; }, t, err) && err == "failed (3)" && t.startMs < 0);
        real.empty() ? unsetenv("AMP_KANTI") : setenv("AMP_KANTI", real.c_str(), 1);
    }

    // What can go wrong with a program
    S::Settings s;
    s.on = true;
    s.engine = "dectalk";
    vector<int16_t> p;
    CHECK(!S::speak(s, "Hello", p, err) && err == "DECtalk isn't installed");
    s.engine = "espeak";
    CHECK(!S::speak(s, " [] ", p, err));
    const char* FAKE = "/tmp/speech-test-fake.sh";
    setenv("AMP_ESPEAK", FAKE, 1);
    script(FAKE, "exit 3");
    CHECK(!S::speak(s, "Hello", p, err) && err == "failed (3)");
    script(FAKE, "kill -9 $$");
    CHECK(!S::speak(s, "Hello", p, err) && err.starts_with("stopped"));
    script(FAKE, "true");
    CHECK(!S::speak(s, "Hello", p, err) && err == "didn't give any audio");
    script(FAKE, "cat /dev/zero");
    CHECK(!S::speak(s, "Hello", p, err) && err.starts_with("took"));
    // It runs at a low priority and in the ordinary scheduler, with a limit on its memory
    script(FAKE, "(ulimit -v; cat /proc/self/stat | cut -d' ' -f19,41; ls /proc/self/fd | wc -l) > /tmp/speech-test-limits");
    S::speak(s, "Hello", p, err);
    {
        ifstream f("/tmp/speech-test-limits");
        int memory = 0, niceness = 0, policy = -1, files = 99;
        f >> memory >> niceness >> policy >> files;
        CHECK(memory == 262144 && niceness == 10 && policy == 0 && files <= 6);
    }

    // What is spelled
    CHECK(S::spellLetters("K A 1 A B C, Node 4 5, connected.", S::Letters::ESPEAK) == "K eh 1 eh B C, Node 4 5, connected.");
    CHECK(S::spellLetters("W 1 A connected. A dog and A. B", S::Letters::ESPEAK) == "W 1 eh connected. A dog and A. B");
    CHECK(S::spellLetters("N 5 W V A, 5 watts. A dog", S::Letters::KANTI) == "N 5 double you vee ay, 5 watts. A dog");
    CHECK(S::spellLetters("A", S::Letters::ESPEAK) == "A" && S::spellLetters("", S::Letters::DECTALK) == "" && 
        S::spellLetters("N 2 D Y A", S::Letters::ESPEAK) == "N 2 D Y eh");
    CHECK(S::spellLetters("W 6 E K connected. A dog, Node 4 5", S::Letters::DECTALK) == 
        "[d'ahbelyxuw] 6 ['iy] [k'ey] connected. A dog, Node 4 5");
    CHECK(S::spellLetters("W 6 E K connected. A dog &amp; Node 4 5", S::Letters::SAPI) == 
        "<spell>W</spell> 6 <spell>E</spell> <spell>K</spell> connected. A dog &amp; Node 4 5");
    CHECK(S::spellCalls("CQ de W6EK, KA1ABC and 2E0ABC. MP3 B2 508429 w6ek W6EKLMNO") == 
        "CQ de W 6 E K, K A 1 A B C and 2 E 0 A B C. MP3 B2 508429 w6ek W6EKLMNO");
    CHECK(S::spellCalls("") == "" && S::spellCalls("N2DYI") == "N 2 D Y I");

    // What the engines start with, and the settings that are the Bridge's
    {
        const S::Settings d = S::parse({ { "speechEngine", "dectalk" } }), e = S::parse(json::object());
        CHECK(d.rate == 300 && d.pitch == 35 && e.rate == 220 && e.pitch == 50);
        CHECK(e.duck == 9 && !e.hold && !e.messages && e.all && !e.network && e.names == "node" && !e.on);
        const S::Settings f = S::parse({ { "speechDuck", "99" }, { "speechHold", "1" }, { "speechMessages", "1" }, 
            { "speechNames", "both" }, { "speechAnnounce", "commands" } });
        const S::Settings g = S::parse({ { "speechAnnounce", "network" } });
        CHECK(g.all && g.network && !f.network);
        CHECK(f.duck == 40 && f.hold && f.messages && !f.all && f.names == "both");
        CHECK(S::parse({ { "speechNames", "x" }, { "speechDuck", "x" } }).names == "node");
    }

    // The service: audio and one end for each request, and only the end when it is off or fails
    unsetenv("AMP_ESPEAK");
    Log log([](const char*, const char*, const char*) { });
    Bus bus;
    {
        SpeechService service(log, bus);
        service.start();
        auto ask = [&](unsigned call, const char* text) {
            PayloadTTS t;
            strcpy(t.req, text);
            MessageWrapper m(Message::Type::TTS_REQ, 0, sizeof(t), (const uint8_t*)&t, 0, 0);
            m.setSource(10, call);
            m.setDest(20, Message::BROADCAST);
            service.consume(m);
        };
        auto ends = [&](int n) {
            for (int i = 0; i < 100; i++) {
                { lock_guard<mutex> lock(bus.mx); if (bus.ends >= n) return bus.ends == n; }
                this_thread::sleep_for(chrono::milliseconds(50));
            }
            return false;
        };
        ask(7, "Off.");
        CHECK(ends(1) && bus.frames == 0 && bus.call == 7);
        s = S::Settings();
        s.on = true;
        service.setSettings(s);
        ask(8, "Node connected.");
        CHECK(ends(2) && bus.frames > 30 && bus.call == 8);
        for (int i = 0; i < 30; i++)
            ask(9, "a");
        CHECK(ends(32));
        s.engine = "dectalk";
        service.setSettings(s);
        const int before = bus.frames;
        // (another engine speaks if this one isn't installed)
        CHECK(S::usable(s).engine == "espeak" && S::usable(s).rate == 220 && S::usable(s).pitch == 50 && 
            S::usable(s).accent == "en-gb" && S::usable(s).on);
        ask(9, "Hello");
        CHECK(ends(33) && bus.frames > before);
        // (and nothing is said if there is none)
        setenv("AMP_ESPEAK", "/nonexistent", 1);
        setenv("AMP_TGSB", "/nonexistent", 1);
        setenv("AMP_KANTI", "/nonexistent", 1);
        const int then = bus.frames;
        CHECK(S::usable(s).engine == "dectalk");
        ask(9, "Hello");
        CHECK(ends(34) && bus.frames == then);
    }

    cout << (failures ? "FAILED" : "Speech service tests passed") << endl;
    return failures ? 1 : 0;
}
