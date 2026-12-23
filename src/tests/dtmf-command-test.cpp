/*
 The DTMF commands of a node's own radio: *4 (command mode), node 0 (the last one), and that 
 commands start with *. A Bridge with a radio and calls that are only messages.
 */
#include <cassert>
#include <cstring>
#include <fstream>
#include <iostream>
#include <string>

#include "kc1fsz-tools/Clock.h"
#include "kc1fsz-tools/Log.h"

#include "Bridge.h"
#include "BridgeCall.h"
#include "Message.h"
#include "amp/Ampersand.h"

using namespace std;
using namespace kc1fsz;
using namespace kc1fsz::amp;

static int failures = 0;
#define CHECK(c) do { if (!(c)) { cout << "FAIL line " << __LINE__ << ": " #c << endl; failures++; } } while (0)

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
        else if (m.isSignal(Message::SignalType::CALL_NODE))
            called += string(((const PayloadCall*)m.body())->targetNumber) + " ";
        else if (m.isSignal(Message::SignalType::DROP_CALL))
            dropped += to_string(m.getDestCallId()) + " ";
    }
    string digits, tones, called, dropped;
};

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

    cout << (failures ? "FAILED" : "DTMF command tests passed") << endl;
    return failures ? 1 : 0;
}
