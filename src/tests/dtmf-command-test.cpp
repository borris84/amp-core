/*
 The DTMF commands of a node's own radio: *4 (command mode), node 0 (the last one), and that 
 commands start with *. A Bridge with a radio and calls that are only messages.
 */
#include <cassert>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iostream>
#include <string>

#include "kc1fsz-tools/Clock.h"
#include "kc1fsz-tools/Log.h"

#include "Bridge.h"
#include "BridgeCall.h"
#include "Message.h"
#include "NodeDatabase.h"
#include "amp/Ampersand.h"

using namespace std;
using namespace kc1fsz;
using namespace kc1fsz::amp;

static int failures = 0;
// (what was said last, for the ones that are about that)
static std::string lastSaid;
#define CHECK(c) do { if (!(c)) { cout << "FAIL line " << __LINE__ << ": " #c << " (said: " << lastSaid << ")" << endl; failures++; } } while (0)

static const unsigned NET = 1, RADIO = 2, BRIDGE = 10, CALLS = 8;

struct FakeClock : public Clock {
    uint32_t time() const override { return us / 1000; }
    uint64_t timeUs() const override { return us; }
    uint64_t us = 1000000000;
};

// Everything that the bridge sends: "<call>:<digit>", tones, and nodes that are called or dropped
struct Bus : public MessageConsumer {
    void consume(const Message& m) override {
        if (m.isSignal(Message::SignalType::DTMF_GEN) && m.getDestBusId() == NET)
            digits += to_string(m.getDestCallId()) + ":" + (char)((const PayloadDtmfGen*)m.body())->symbol + " ";
        else if (m.isSignal(Message::SignalType::TONE) && m.getDestBusId() == RADIO)
            tones += to_string((int)((const PayloadTone*)m.body())->freq) + " ";
        else if (m.getType() == Message::Type::AUDIO && m.getDestBusId() == RADIO) {
            heard.resize(m.size() / 2);
            memcpy(heard.data(), m.body(), m.size());
        }
        else if (m.getType() == Message::Type::TTS_REQ)
            said += to_string(m.getSourceCallId()) + ":" + ((const PayloadTTS*)m.body())->req + "|", said_n++, lastSaid = said;
        else if (m.isSignal(Message::SignalType::CALL_NODE))
            called += string(((const PayloadCall*)m.body())->targetNumber) + " ";
        else if (m.isSignal(Message::SignalType::DROP_CALL))
            dropped += to_string(m.getDestCallId()) + " ";
    }
    string digits, tones, called, dropped, said;
    int said_n = 0;
    // What the radio transmits in this tick
    vector<int16_t> heard;
};

// How loud a tone is in what is heard (its amplitude)
static double toneLevel(const vector<int16_t>& a, double hz) {
    double re = 0, im = 0;
    for (size_t i = 0; i < a.size(); i++) {
        re += a[i] * cos(2 * M_PI * hz * i / 48000);
        im += a[i] * sin(2 * M_PI * hz * i / 48000);
    }
    return a.empty() ? 0 : 2 * sqrt(re * re + im * im) / a.size();
}

static BridgeCall space[CALLS];

int main(int, const char**) {
    Log log([](const char*, const char*, const char*) { });
    FakeClock clock;
    Bus bus;
    Bridge bridge(log, log, clock, bus, BridgeCall::Mode::NORMAL, BRIDGE, 0, 0, 0, NET, 0, 0, space, CALLS);
    bridge.setLocalNodeNumber("508429");

    auto start = [&](unsigned line, unsigned call, const char* node, bool originated) {
        PayloadCallStart p;
        memset((void*)&p, 0, sizeof(p));
        strcpy(p.localNumber, "508429");
        strcpy(p.remoteNumber, node);
        p.codec = CODECType::IAX2_CODEC_SLIN_48K;
        p.startMs = clock.time();
        p.originated = originated;
        p.permanent = line == RADIO;
        MessageWrapper m(Message::Type::SIGNAL, Message::SignalType::CALL_START, sizeof(p), (const uint8_t*)&p, 0, clock.time());
        m.setSource(line, call);
        m.setDest(BRIDGE, Message::UNKNOWN_CALL_ID);
        bridge.consume(m);
    };
    auto end = [&](unsigned call, const char* node) {
        PayloadCallEnd p;
        memset((void*)&p, 0, sizeof(p));
        strcpy(p.remoteNumber, node);
        MessageWrapper m(Message::Type::SIGNAL, Message::SignalType::CALL_END, sizeof(p), (const uint8_t*)&p, 0, clock.time());
        m.setSource(NET, call);
        m.setDest(BRIDGE, Message::UNKNOWN_CALL_ID);
        bridge.consume(m);
    };
    auto dial = [&](unsigned line, unsigned call, const string& digits) {
        for (char d : digits) {
            PayloadDtmfPress p = { .symbol = d };
            MessageWrapper m(Message::Type::SIGNAL, Message::SignalType::DTMF_PRESS, sizeof(p), (const uint8_t*)&p, 0, clock.time());
            m.setSource(line, call);
            m.setDest(BRIDGE, Message::UNKNOWN_CALL_ID);
            bridge.consume(m);
            clock.us += 200000;
        }
    };
    auto tick = [&]() { clock.us += 20000; bridge.audioRateTick(clock.time()); };
    auto wait = [&](int sec) {
        for (int i = 0; i < sec; i++) { tick(); clock.us += 980000; bridge.oneSecTick(); }
    };
    auto next = [&]() { bus.digits = bus.tones = bus.called = bus.dropped = ""; };

    start(RADIO, 1, "radio", false);
    dial(RADIO, 1, "*40");
    wait(6);
    CHECK(bus.digits.empty() && bus.tones == "250 ");

    // One that called us: 0 is that one, as there is no other
    next();
    start(NET, 5, "2000", false);
    dial(RADIO, 1, "*40");
    wait(3);
    CHECK(bus.tones == "900 ");
    dial(RADIO, 1, "4");
    wait(20);
    dial(RADIO, 1, "*70");
    CHECK(bus.digits == "5:4 5:* 5:7 5:0 ");
    dial(RADIO, 1, "#");
    wait(3);
    CHECK(bus.tones == "900 450 ");
    // It is over: the node's own commands again
    next();
    dial(RADIO, 1, "6");
    wait(5);
    CHECK(bus.digits.empty());

    // We connect to 55553: that is node 0 now. All in one go too.
    start(NET, 6, "55553", true);
    next();
    dial(RADIO, 1, "*400#");
    wait(5);
    CHECK(bus.digits == "6:0 " && bus.tones == "450 ");
    next();
    dial(RADIO, 1, "*4555536#");
    dial(RADIO, 1, "*420001#");
    wait(5);
    CHECK(bus.digits == "6:6 5:1 ");
    // The last one that was commanded: 2000. One that calls in doesn't change it.
    start(NET, 7, "3000", false);
    next();
    dial(RADIO, 1, "*402#");
    CHECK(bus.digits == "5:2 ");

    // A number that is the start of another one waits for the rest
    start(NET, 8, "20001", false);
    next();
    dial(RADIO, 1, "*4200013#");
    wait(5);
    CHECK(bus.digits == "8:3 ");
    end(8, "20001");

    // Command mode ends with the link, and doesn't start again with the next one
    next();
    dial(RADIO, 1, "*455553");
    end(6, "55553");
    wait(3);
    CHECK(bus.tones == "450 ");
    start(NET, 9, "55553", true);
    dial(RADIO, 1, "4");
    wait(5);
    CHECK(bus.digits.empty());

    // *10 disconnects the last one, *30 calls it again
    next();
    dial(RADIO, 1, "*10");
    wait(5);
    CHECK(bus.dropped == "9 ");
    end(9, "55553");
    dial(RADIO, 1, "*30");
    wait(5);
    CHECK(bus.called == "55553 ");

    // With the list of nodes: called at the last digit, and once
    {
        ofstream f("/tmp/dtmf-command-test-nodes.txt");
        for (const char* n : { "2000", "55553", "46018", "460181", "55560", "30123" })
            f << n << "|N0CALL|Test|Here\n";
    }
    NodeDatabase nodes(log);
    CHECK(nodes.loadFile("/tmp/dtmf-command-test-nodes.txt"));
    CHECK(nodes.isComplete("55553") && !nodes.isComplete("5555") && !nodes.isComplete("46018") && 
        nodes.isComplete("460181") && !nodes.isComplete("99999") && !nodes.isComplete(""));
    bridge.setDialList(&nodes);
    auto now = [&](const char* digits) { next(); dial(RADIO, 1, digits); tick(); };
    now("*355553");
    CHECK(bus.called == "55553 ");
    wait(5);
    CHECK(bus.called == "55553 ");
    now("*355560#");
    wait(5);
    CHECK(bus.called == "55560 ");
    // Another one could follow: it waits, or # ends it
    now("*346018");
    CHECK(bus.called.empty());
    wait(5);
    CHECK(bus.called == "46018 ");
    now("*3460181");
    CHECK(bus.called == "460181 ");
    now("*399999");
    CHECK(bus.called.empty());
    wait(5);
    CHECK(bus.called == "99999 ");
    now("*31999#");
    CHECK(bus.called == "1999 ");
    // *1 doesn't need the list, only that it is connected
    now("*13000");
    CHECK(bus.dropped == "7 ");
    // Two in one go
    now("*355553*355560");
    CHECK(bus.called == "55553 55560 ");

    // No *: not a command
    next();
    dial(RADIO, 1, "13000");
    wait(5);
    dial(RADIO, 1, "33000");
    wait(5);
    CHECK(bus.dropped.empty() && bus.called.empty());

    // A station that is connected can't send to the others
    dial(NET, 7, "*420005");
    wait(5);
    dial(NET, 7, "*405");
    wait(5);
    CHECK(bus.digits.empty() && bus.tones.empty());

    // From the page
    CHECK(bridge.sendDtmf("", "1").find("more than one") != string::npos);
    CHECK(bridge.sendDtmf("3000", "12") == "Sent 12 to 3000.\n" && bus.digits == "7:1 7:2 ");
    CHECK(bridge.sendDtmf("radio", "1").starts_with("Nothing"));

    // Speech on the radio. Off: only the one who gave a command is told (above)
    auto fail = [&](const char* node) {
        PayloadCallFailed p;
        memset((void*)&p, 0, sizeof(p));
        strcpy(p.targetNumber, node);
        strcpy(p.message, "No answer");
        MessageWrapper m(Message::Type::SIGNAL, Message::SignalType::CALL_FAILED, sizeof(p), (const uint8_t*)&p, 0, clock.time());
        m.setSource(NET, Message::UNKNOWN_CALL_ID);
        m.setDest(BRIDGE, Message::UNKNOWN_CALL_ID);
        bridge.consume(m);
    };
    auto said = [&](const char* what) { return bus.said.find(what) != string::npos; };
    auto quiet = [&]() { bus.said.clear(); bus.said_n = 0; };
    wait(120);
    quiet();
    start(NET, 20, "41000", false);
    end(20, "41000");
    fail("41001");
    CHECK(bus.said_n == 0);
    // On: the radio is told about all of them, and nobody else is
    bridge.setRadioSpeech({ .on = true });
    start(NET, 21, "41000", false);
    CHECK(bus.said_n == 1 && said("Node 4 1 0 0 0") && said("connected."));
    quiet();
    fail("41001");
    CHECK(bus.said_n == 1 && said("Unable to connect to node 4 1 0 0 1") && said("No answer"));
    quiet();
    end(21, "41000");
    CHECK(bus.said_n == 1 && said("disconnected."));
    // One that never was up
    quiet();
    end(77, "41000");
    CHECK(bus.said_n == 0);
    // Command mode in words, without the tones
    start(NET, 22, "41000", true);
    next();
    quiet();
    dial(RADIO, 1, "*441000");
    wait(3);
    CHECK(said("Command mode, node 4 1 0 0 0") && bus.tones.empty());
    dial(RADIO, 1, "#");
    wait(3);
    CHECK(said("Command mode off.") && bus.tones.empty());
    // Only after a command
    wait(120);
    bridge.setRadioSpeech({ .on = true, .all = false });
    quiet();
    start(NET, 23, "42000", false);
    end(23, "42000");
    CHECK(bus.said_n == 0);

    end(22, "41000");

    // Speech over a conversation: the conversation stays as it is, and the speech is 
    // 9 dB quieter than without it. Tones stand in for them: 400 Hz talks, 1000 Hz speaks.
    const int TALKER = 30;
    // (what the speech for the radio goes to: the first call that came up)
    const unsigned RADIO_SESSION = 0x10000;
    const string TO = to_string(RADIO_SESSION) + ":";
    auto sound = [&](Message::Type type, CODECType codec, unsigned line, unsigned call, double hz) {
        int16_t pcm[BLOCK_SIZE_48K];
        for (unsigned i = 0; i < BLOCK_SIZE_48K; i++)
            pcm[i] = 6000 * sin(2 * M_PI * hz * i / 48000);
        MessageWrapper m(type, codec, sizeof(pcm), (const uint8_t*)pcm, clock.time(), clock.time());
        m.setSource(line, call);
        m.setDest(BRIDGE, type == Message::Type::TTS_AUDIO ? RADIO_SESSION : Message::UNKNOWN_CALL_ID);
        bridge.consume(m);
    };
    auto talk = [&]() { sound(Message::Type::AUDIO, CODECType::IAX2_CODEC_SLIN_48K, NET, TALKER, 400); };
    auto speak = [&](int frames) {
        for (int i = 0; i < frames; i++)
            sound(Message::Type::TTS_AUDIO, CODECType::IAX2_CODEC_PCM_48K, 20, 1, 1000);
        MessageEmpty m(Message::Type::TTS_END, 0, 0, clock.time());
        m.setSource(20, 1);
        m.setDest(BRIDGE, RADIO_SESSION);
        bridge.consume(m);
    };
    // Ticks, with someone talking or not; the lowest and highest levels of both in the last half
    double talkLow, talkHigh, speechLow, speechHigh;
    bool keyed = false;
    auto run = [&](int ticks, bool talking) {
        if (keyed && !talking) {
            MessageEmpty m = MessageEmpty::signal(Message::SignalType::RADIO_UNKEY);
            m.setSource(NET, TALKER);
            m.setDest(BRIDGE, Message::UNKNOWN_CALL_ID);
            bridge.consume(m);
        }
        keyed = talking;
        talkLow = speechLow = 1e9;
        talkHigh = speechHigh = 0;
        for (int i = 0; i < ticks; i++) {
            if (talking)
                talk();
            bus.heard.clear();
            tick();
            if (i < ticks / 2)
                continue;
            const double t = toneLevel(bus.heard, 400), s = toneLevel(bus.heard, 1000);
            talkLow = min(talkLow, t); talkHigh = max(talkHigh, t);
            speechLow = min(speechLow, s); speechHigh = max(speechHigh, s);
        }
    };
    auto near = [](double a, double b) { return fabs(a - b) < 0.03 * 6000 + 0.03 * b; };
    auto settle = [&]() { run(200, false); bus.heard.clear(); };
    bridge.setRadioSpeech({ .on = true });
    start(NET, TALKER, "43000", false);
    speak(0);
    settle();
    speak(40);
    run(30, false);
    CHECK(near(speechLow, 6000) && near(speechHigh, 6000));
    settle();
    run(60, true);
    CHECK(near(talkLow, 6000) && near(talkHigh, 6000) && speechHigh < 50);
    speak(60);
    run(50, true);
    cout << "speech over a talker: the talker " << talkLow << " to " << talkHigh << ", speech " << speechLow << " to " 
        << speechHigh << " (6000 each alone)" << endl;
    CHECK(near(talkLow, 6000) && near(talkHigh, 6000));
    CHECK(near(speechLow, 6000 * pow(10, -9 / 20.0)) && near(speechHigh, 6000 * pow(10, -9 / 20.0)));
    settle();
    // The talker stops: the speech comes back up
    speak(150);
    run(40, true);
    run(100, false);
    CHECK(near(speechLow, 6000) && near(speechHigh, 6000) && talkHigh < 50);
    settle();
    // Not lowered at all
    bridge.setRadioSpeech({ .on = true, .duckDb = 0 });
    run(40, true);
    speak(60);
    run(50, true);
    CHECK(near(speechLow, 6000) && near(talkLow, 6000));
    settle();

    // (nothing that was asked for before is on its way any more)
    auto answered = [&]() { for (int i = 0; i < 60; i++) speak(0); };
    answered();
    // Waiting until nobody transmits: nothing is asked for before that
    bridge.setRadioSpeech({ .on = true, .hold = true });
    settle();
    run(40, true);
    quiet();
    start(NET, 31, "44000", false);
    start(NET, 32, "44001", false);
    run(200, true);
    CHECK(bus.said_n == 0 && near(talkLow, 6000));
    run(30, false);
    CHECK(bus.said_n == 0);
    run(100, false);
    CHECK(bus.said_n == 1 && said("4 4 0 0 0"));
    // Someone starts before the speech is there: it waits again, all of it
    run(40, true);
    speak(20);
    run(60, true);
    CHECK(speechHigh < 50 && near(talkLow, 6000) && bus.said_n == 1);
    run(2, false);
    double heardSpeech = 0;
    for (int i = 0; i < 120; i++) {
        bus.heard.clear();
        tick();
        heardSpeech += toneLevel(bus.heard, 1000) > 5000;
    }
    CHECK(heardSpeech == 20);
    // ...and then the next one
    CHECK(bus.said_n == 2 && said("4 4 0 0 1"));
    speak(0);
    end(31, "44000");
    end(32, "44001");
    settle();
    speak(0);
    settle();
    speak(0);
    settle();

    // Speech that never comes holds up the rest for 30 s
    answered();
    quiet();
    start(NET, 33, "44002", false);
    start(NET, 34, "44003", false);
    run(1000, false);
    CHECK(bus.said_n == 1);
    run(700, false);
    CHECK(bus.said_n == 2);
    end(33, "44002");
    end(34, "44003");
    for (int i = 0; i < 5; i++) {
        speak(0);
        settle();
    }

    // Call signs, from the node list
    const char* LIST = "/tmp/dtmf-command-test-list.txt";
    {
        ofstream f(LIST);
        f << "45000|KA1ABC|Test|Nowhere\n45001|Some Hub|Test|Nowhere\n";
    }
    NodeDatabase names(log);
    CHECK(names.loadFile(LIST));
    bridge.setDialList(&names);
    using Names = Bridge::RadioSpeech::Names;
    auto connects = [&](const char* node, Names n) {
        bridge.setRadioSpeech({ .on = true, .names = n });
        quiet();
        start(NET, 40, node, false);
        const string s = bus.said;
        end(40, node);
        return s;
    };
    CHECK(connects("45000", Names::NODE) == TO + "Node 4 5 0 0 0 connected.|");
    CHECK(connects("45000", Names::CALL) == TO + "K A 1 A B C connected.|");
    CHECK(connects("45000", Names::BOTH) == TO + "K A 1 A B C, Node 4 5 0 0 0, connected.|");
    CHECK(connects("45001", Names::CALL) == TO + "Some Hub connected.|");
    CHECK(connects("45002", Names::CALL) == TO + "Node 4 5 0 0 2 connected.|");

    // Text messages: only when they are turned on, for us or everyone, and not too many
    auto message = [&](const char* text) {
        MessageWrapper m(Message::Type::SIGNAL, Message::SignalType::CALL_MESSAGE, strlen(text) + 1, 
            (const uint8_t*)text, 0, clock.time());
        m.setSource(NET, TALKER);
        m.setDest(BRIDGE, Message::UNKNOWN_CALL_ID);
        bridge.consume(m);
    };
    answered();
    settle();
    quiet();
    message("45000 0 Hello there");
    settle();
    CHECK(bus.said_n == 0);
    bridge.setRadioSpeech({ .on = true, .messages = true, .names = Names::CALL });
    message("45000 0 Hello there");
    settle();
    CHECK(bus.said == TO + "Message from K A 1 A B C: Hello there|");
    speak(0);
    quiet();
    message("45000 508429 For you");
    settle();
    CHECK(said("For you"));
    speak(0);
    quiet();
    message("45000 99999 For another");
    message("45000 0");
    message("45000 0  ");
    message("4;5 0 no");
    message("");
    settle();
    CHECK(bus.said_n == 0);
    message("N2DYI-L 0 From EchoLink");
    settle();
    CHECK(bus.said == TO + "Message from N 2 D Y I: From EchoLink|");
    speak(0);
    quiet();
    message(("45000 0 " + string(299, 'x') + "\xC3\xA9 and more").c_str());
    settle();
    CHECK(bus.said_n == 1 && said("xxx|"));
    speak(0);
    quiet();
    for (int i = 0; i < 20; i++)
        message("45000 0 Again");
    for (int i = 0; i < 20; i++) {
        settle();
        speak(0);
    }
    CHECK(bus.said_n == 3);

    // The parrot, and out of it with # or *76
    bridge.setRadioSpeech({ .on = true });
    for (const char* out : { "#", "*76", "6#", "6*76", "4*76", "4#" }) {
        answered();
        settle();
        quiet();
        dial(RADIO, 1, "*76");
        for (int i = 0; i < 20; i++)
            tick();
        // (straight away, without the greeting of a parrot that is called)
        CHECK(bus.said_n == 1 && said("Ready to record."));
        CHECK(bus.said.find("onnected") == string::npos && bus.said.find("registered") == string::npos &&
            bus.said.find("CODEC") == string::npos);
        // In it, the conference isn't heard
        run(40, true);
        CHECK(talkHigh < 50);
        quiet();
        dial(RADIO, 1, out);
        // (what the parrot was saying comes now: it isn't heard)
        speak(20);
        run(60, true);
        CHECK(near(talkLow, 6000) && speechHigh < 50);
        wait(3);
        CHECK(said("Parrot off."));
        speak(0);
        settle();
        // Commands work again
        next();
        dial(RADIO, 1, "*355555");
        wait(4);
        CHECK(bus.called == "55555 ");
        fail("55555");
        wait(1);
    }
    // Its sounds: 1 a sweep, 2 a tone and 3 white noise (5 s)
    for (const char* key : { "1", "2", "3" }) {
        answered();
        settle();
        dial(RADIO, 1, "*76");
        run(10, false);
        speak(0);
        run(250, false);
        speak(0);
        run(20, false);
        dial(RADIO, 1, key);
        int loud = 0;
        for (int i = 0; i < 400; i++) {
            bus.heard.clear();
            tick();
            double sum = 0;
            for (int16_t v : bus.heard)
                sum += (double)v * v;
            loud += !bus.heard.empty() && sqrt(sum / bus.heard.size()) > 3000;
        }
        cout << "parrot " << key << ": " << loud * 20 << " ms of sound" << endl;
        CHECK(loud > 200);
        dial(RADIO, 1, "#");
        run(200, false);
    }
    // One that the parrot has: 7 isn't taken for the end of anything
    answered();
    quiet();
    dial(RADIO, 1, "*76");
    dial(RADIO, 1, "*71");
    run(40, true);
    CHECK(talkHigh < 50);
    dial(RADIO, 1, "#");
    // Without speech, a tone
    answered();
    bridge.setRadioSpeech({ });
    wait(3);
    next();
    dial(RADIO, 1, "*76");
    wait(1);
    dial(RADIO, 1, "#");
    wait(3);
    CHECK(bus.tones == "450 ");

    cout << (failures ? "FAILED" : "DTMF command tests passed") << endl;
    return failures ? 1 : 0;
}
