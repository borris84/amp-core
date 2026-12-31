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
/*
The COS and PTT signals when their device comes and goes, and which courtesy tone 
plays when. The far end of a pseudo-terminal is the HID device: closing it makes 
reads fail and the poll hang up, as when a USB interface is unplugged.
*/
#include <fcntl.h>
#include <stdlib.h>
#include <termios.h>
#include <unistd.h>

#include <cmath>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

#include "kc1fsz-tools/Log.h"
#include "kc1fsz-tools/Clock.h"

#include "LineRadio.h"
#include "Message.h"
#include "MessageConsumer.h"
#include "SignalIn.h"
#include "SignalOut.h"

using namespace std;
using namespace kc1fsz;

static int failures = 0;
#define CHECK(c) do { if (!(c)) { failures++; \
    cout << "FAIL line " << __LINE__ << ": " << #c << endl; } } while (0)

class FakeClock : public Clock {
public:
    uint32_t time() const override { return (uint32_t)(us / 1000); }
    uint64_t timeUs() const override { return us; }
    uint64_t us = 1000000;
};

class Recorder : public MessageConsumer {
public:
    void consume(const Message& m) override {
        if (m.isSignal(Message::SignalType::COS_ON)) log += "C";
        else if (m.isSignal(Message::SignalType::COS_OFF)) log += "c";
        else if (m.isSignal(Message::SignalType::PTT_ON)) log += "P";
        else if (m.isSignal(Message::SignalType::PTT_OFF)) log += "p";
    }
    string take() { string r = log; log.clear(); return r; }
    string log;
};

/** Something that can be opened as a HID device, and unplugged. */
class FakeDevice {
public:
    FakeDevice() {
        fd = posix_openpt(O_RDWR | O_NOCTTY | O_NONBLOCK);
        grantpt(fd);
        unlockpt(fd);
        name = ptsname(fd);
        termios t;
        tcgetattr(fd, &t);
        cfmakeraw(&t);
        tcsetattr(fd, TCSANOW, &t);
    }
    ~FakeDevice() { unplug(); }
    void unplug() { if (fd != -1) ::close(fd); fd = -1; }
    void report(uint8_t buttons) {
        const uint8_t p[4] = { buttons, 0, 0, 0 };
        if (write(fd, p, 4) != 4) failures++;
    }
    /** The last PTT level written (-1: nothing was). */
    int ptt() {
        uint8_t b[256];
        int n = read(fd, b, sizeof(b));
        return n < 5 ? -1 : (b[n - 2] ? 1 : 0);
    }
    int fd = -1;
    string name;
};

static void signalInTest(Log& log) {
    FakeClock clock;
    Recorder bus;
    amp::SignalIn in(log, clock, bus, 2, Message::SignalType::COS_ON, Message::SignalType::COS_OFF);

    // Nothing is open, and making or closing one doesn't touch descriptor 0
    CHECK(!in.isOpen());
    in.close();
    CHECK(fcntl(0, F_GETFD) != -1);

    // Not there yet: found when it shows up
    FakeDevice* dev = nullptr;
    int tries = 0, retries = 0;
    auto opener = [&](bool retry) {
        tries++;
        if (retry) retries++;
        return dev ? in.openHid(dev->name.c_str(), "voldn") : -3;
    };
    CHECK(in.connect(opener) == -3);
    CHECK(tries == 1 && retries == 0 && !in.isOpen());
    in.oneSecTick(); in.oneSecTick();
    CHECK(retries == 1 && !in.isOpen());
    dev = new FakeDevice();
    in.oneSecTick(); in.oneSecTick();
    CHECK(in.isOpen());

    // The other button isn't the signal
    dev->report(0x01); in.audioRateTick(0);
    CHECK(bus.take() == "");
    dev->report(0x03); in.audioRateTick(0);
    CHECK(bus.take() == "C");
    dev->report(0x02); in.audioRateTick(0);
    CHECK(bus.take() == "");
    dev->report(0x00); in.audioRateTick(0);
    CHECK(bus.take() == "c");

    // Unplugged while active: it goes inactive, and comes back under another name
    dev->report(0x02); in.audioRateTick(0);
    CHECK(bus.take() == "C");
    FakeDevice* old = dev;
    FakeDevice* fresh = new FakeDevice();
    CHECK(fresh->name != old->name);
    old->unplug();
    dev = nullptr;
    in.audioRateTick(0);
    CHECK(bus.take() == "c");
    CHECK(!in.isOpen());
    in.oneSecTick(); in.oneSecTick(); in.oneSecTick();
    CHECK(!in.isOpen());
    dev = fresh;
    in.oneSecTick(); in.oneSecTick();
    CHECK(in.isOpen());
    dev->report(0x02); in.audioRateTick(0);
    CHECK(bus.take() == "C");

    // A save that changes nothing leaves it alone, another signal ends it
    CHECK(in.connect(opener) == 0);
    CHECK(bus.take() == "");
    CHECK(in.openHid(dev->name.c_str(), "volup") == 0);
    CHECK(bus.take() == "c");

    // Inverted: active is the low level
    in.setInvert(true);
    dev->report(0x01); in.audioRateTick(0);
    CHECK(bus.take() == "");
    dev->report(0x00); in.audioRateTick(0);
    CHECK(bus.take() == "C");
    in.close();
    CHECK(bus.take() == "c");

    // Closed is for good
    const int before = tries;
    for (int i = 0; i < 5; i++) in.oneSecTick();
    CHECK(tries == before);
    delete old;
    delete fresh;
}

static void signalOutTest(Log& log) {
    FakeClock clock;
    Recorder bus;
    amp::SignalOut out(log, clock, bus, Message::SignalType::PTT_ON, Message::SignalType::PTT_OFF);
    CHECK(!out.isOpen());
    CHECK(fcntl(0, F_GETFD) != -1);
    auto tick = [&](unsigned ms) {
        for (unsigned i = 0; i < ms; i += 20) { clock.us += 20000; out.audioRateTick(0); }
    };
    MessageEmpty on = MessageEmpty::signal(Message::SignalType::PTT_ON);
    MessageEmpty off = MessageEmpty::signal(Message::SignalType::PTT_OFF);

    FakeDevice* dev = new FakeDevice();
    CHECK(out.connect([&](bool) { return dev ? out.openHid(dev->name.c_str(), "gpio3") : -3; }) == 0);
    CHECK(dev->ptt() == 0);
    out.consume(on); tick(40);
    CHECK(dev->ptt() == 1);
    out.consume(off); tick(400);
    CHECK(dev->ptt() == 0);

    // Unplugged while nothing is happening is noticed; keyed when it comes back
    FakeDevice* old = dev;
    old->unplug();
    dev = nullptr;
    out.oneSecTick();
    CHECK(!out.isOpen());
    out.consume(on); tick(40);
    dev = new FakeDevice();
    out.oneSecTick(); out.oneSecTick();
    CHECK(out.isOpen());
    CHECK(dev->ptt() == 1);
    out.consume(off); tick(400);
    CHECK(dev->ptt() == 0);

    // Unplugged while on: the write fails, or the check finds it
    dev->unplug();
    out.consume(on); tick(40);
    out.oneSecTick();
    CHECK(!out.isOpen());
    delete old;
    delete dev;
}

/** COS and PTT on the same device, as on a CM108 */
static void togetherTest(Log& log) {
    FakeClock clock;
    Recorder bus;
    amp::SignalIn in(log, clock, bus, 2, Message::SignalType::COS_ON, Message::SignalType::COS_OFF);
    amp::SignalOut out(log, clock, bus, Message::SignalType::PTT_ON, Message::SignalType::PTT_OFF);
    FakeDevice a, b;
    CHECK(in.openHid(a.name.c_str(), "voldn") == 0);
    CHECK(out.openHid(a.name.c_str(), "gpio3") == 0);
    CHECK(a.ptt() == 0);
    // Moving one must not move (or close) the other
    CHECK(in.openHid(b.name.c_str(), "voldn") == 0);
    out.consume(MessageEmpty::signal(Message::SignalType::PTT_ON));
    clock.us += 20000; out.audioRateTick(0);
    CHECK(a.ptt() == 1);
    CHECK(b.ptt() == -1);
    in.close();
    CHECK(out.isOpen());
}

class FakeRadio : public LineRadio {
public:
    FakeRadio(Log& l, Clock& c, MessageConsumer& m) : LineRadio(l, c, m, 2, 1, 10, 0, 31, 1) { }
    PlayStatus _playPCM48k(int16_t* pcm, unsigned n) override {
        // The frequency, from the zero crossings
        for (unsigned i = 0; i < n; i++) {
            const bool up = pcm[i] >= 0;
            if (up != lastUp) crossings++;
            lastUp = up;
        }
        samples += n;
        pcmOut.insert(pcmOut.end(), pcm, pcm + n);
        return PlayStatus::STATUS_OK;
    }
    int hz() const { return samples ? (int)std::lround(crossings / 2.0 / (samples / 48000.0)) : 0; }
    int ms() const { return samples / 48; }
    /** As the sound device does it: 20 ms of received audio, all of one value. */
    void hearBlock(const int16_t* block) { _processCapturedAudio(block, 960); }
    void hear(int16_t value) { 
        vector<int16_t> block(960, value); 
        _processCapturedAudio(block.data(), 960); 
    }
    void clear() { crossings = samples = 0; pcmOut.clear(); }
    /** The level of one frequency (its peak), in part of what was played. */
    double level(double f, unsigned fromMs, unsigned toMs) const {
        double re = 0, im = 0;
        const size_t a = fromMs * 48, b = std::min<size_t>(toMs * 48, pcmOut.size());
        for (size_t i = a; i < b; i++) {
            re += pcmOut[i] * std::cos(2 * M_PI * f * i / 48000); im += pcmOut[i] * std::sin(2 * M_PI * f * i / 48000);
        }
        return b > a ? 2 * std::hypot(re, im) / (b - a) : 0;
    }
    int peak(unsigned fromMs, unsigned toMs) const {
        int p = 0;
        for (size_t i = fromMs * 48; i < std::min<size_t>(toMs * 48, pcmOut.size()); i++) p = std::max(p, abs((int)pcmOut[i]));
        return p;
    }
    void _receiveSwitch(bool on) override { switched += on ? '1' : '0'; }
    string switched;
    vector<int16_t> pcmOut;
    unsigned crossings = 0, samples = 0;
    bool lastUp = false;
};

static void courtesyTest(Log& log) {
    FakeClock clock;
    Recorder bus;
    FakeRadio radio(log, clock, bus);
    unsigned links = 0;
    radio.setLinkCounter([&]() { return links; });
    radio.setCourtesyTone(LineRadio::COURTESY_LOCAL, "(500,0,200,2048)");
    radio.setCourtesyTone(LineRadio::COURTESY_REMOTE, "(1000,0,200,2048)");
    radio.setCourtesyTone(LineRadio::COURTESY_UNLINKED, "(2000,0,200,2048)");
    radio.setCourtesyDelay(100);
    radio.setHangDelay(100);
    radio.setCourtesyEnabled(true);

    auto run = [&](unsigned ms) {
        for (unsigned i = 0; i < ms; i += 20) { clock.us += 20000; radio.audioRateTick(clock.time()); }
    };
    auto cos = [&](bool on) {
        radio.consume(MessageEmpty::signal(on ? Message::SignalType::COS_ON : Message::SignalType::COS_OFF)); };
    auto play = [&](unsigned ms) {
        vector<int16_t> silence(960, 0);
        for (unsigned i = 0; i < ms; i += 20) {
            MessageWrapper m(Message::Type::AUDIO, CODECType::IAX2_CODEC_PCM_48K, 1920, 
                (const uint8_t*)silence.data(), 0, clock.time());
            radio.consume(m);
            run(20);
        }
        radio.clear();
    };
    auto near = [&](int hz) { return abs(radio.hz() - hz) <= hz / 20 + 5 && abs(radio.ms() - 200) <= 40; };
    auto fresh = [&]() { run(2000); radio.clear(); bus.take(); };

    // Keyed with nothing linked, then with a station linked. The transmitter is keyed
    // for the tone and let go after it.
    fresh();
    cos(true); run(500); CHECK(radio.ms() == 0); cos(false); run(1500);
    CHECK(near(2000)); CHECK(bus.take() == "Pp");
    links = 1; fresh();
    cos(true); run(500); cos(false); run(1500);
    CHECK(near(500)); CHECK(bus.take() == "Pp");

    // A linked station
    fresh(); play(1000); run(1500);
    CHECK(near(1000)); CHECK(bus.take() == "Pp");
    // ... also shortly after our own transmission
    fresh(); cos(true); run(300); cos(false); run(60); play(1000); run(1500);
    CHECK(near(1000));

    // One that says that it unkeyed: the tone is there with the next block. Without that 
    // (above) it waits for the delay.
    auto ended = [&](bool voice, bool unkeyed) {
        PayloadPlayEnd p = { .voice = voice, .unkeyed = unkeyed };
        radio.consume(MessageWrapper(Message::Type::SIGNAL, Message::SignalType::PLAY_END, 
            sizeof(p), (const uint8_t*)&p, 0, clock.time()));
    };
    fresh(); play(1000); ended(true, true); run(20);
    CHECK(radio.ms() == 20); run(1500); CHECK(near(1000)); CHECK(bus.take() == "Pp");
    fresh(); play(1000); ended(true, false); run(160);
    CHECK(radio.ms() == 0); run(1500); CHECK(near(1000)); CHECK(bus.take() == "Pp");
    // The unkey comes late, before the tone or after it: one tone
    fresh(); play(1000); ended(true, false); run(120); CHECK(radio.ms() == 0); ended(true, true); run(20);
    CHECK(radio.ms() == 20); run(1500); CHECK(near(1000));
    ended(true, true); run(500); CHECK(near(1000)); CHECK(bus.take() == "Pp");
    // It goes on after all: one tone, at the end
    fresh(); play(500); ended(true, false); run(40); play(500); ended(true, true); run(1500);
    CHECK(near(1000)); CHECK(bus.take() == "Pp");
    // Speech or a recording: no tone, and the next station has its own
    fresh(); play(1000); ended(false, false); run(1500);
    CHECK(radio.ms() == 0); CHECK(bus.take() == "Pp");
    play(1000); ended(true, true); run(1500); CHECK(near(1000));
    // Our own transmission still waits, and has its tone if speech was going on at its end
    fresh(); cos(true); play(1000); cos(false); play(40); ended(true, true); run(40);
    CHECK(radio.ms() == 0); run(1500); CHECK(near(500));
    fresh(); cos(true); play(1000); cos(false); play(40); ended(false, false); run(1500);
    CHECK(near(500));
    fresh(); cos(true); play(1000); cos(false); play(1000); ended(false, false); run(1500);
    CHECK(radio.ms() == 0);

    // Someone else goes on talking: our own tone is there all the same, over it, after the 
    // delay (100 ms) and at its level. Theirs comes when they stop.
    auto talk = [&](unsigned ms, int16_t value) {
        vector<int16_t> pcm(960, value);
        for (unsigned i = 0; i < ms; i += 20) {
            radio.consume(MessageWrapper(Message::Type::AUDIO, CODECType::IAX2_CODEC_PCM_48K, 1920, 
                (const uint8_t*)pcm.data(), 0, clock.time()));
            run(20);
        }
    };
    fresh(); cos(true); talk(1000, 100); radio.clear(); cos(false); talk(1000, 100);
    CHECK(radio.ms() == 1000);
    CHECK(radio.level(500, 0, 80) < 20 && radio.level(500, 320, 1000) < 20);
    CHECK(fabs(radio.level(500, 120, 280) - 2048) < 60);
    CHECK(radio.pcmOut[48 * 50] == 100 && radio.pcmOut[48 * 500] == 100);
    radio.clear(); ended(true, true); run(1500); CHECK(near(1000)); CHECK(bus.take() == "Pp");
    // They start to talk while it waits, or while it plays: it stays, once
    for (unsigned wait : { 40, 180 }) {
        fresh(); cos(true); run(300); cos(false); run(wait); talk(1000, 0); 
        CHECK(near(500) || abs(radio.level(500, 0, 2000) * radio.ms() / 2048 - 200) < 20);
        radio.clear(); run(1500); CHECK(near(1000)); CHECK(bus.take() == "Pp");
    }
    // They stop while it plays: the rest of it follows without a gap, and it's the only one
    for (bool said : { false, true }) {
        fresh(); cos(true); talk(300, 0); cos(false); radio.clear(); talk(180, 0); 
        if (said) ended(true, true);
        run(1500);
        CHECK(abs(radio.ms() - 300) <= 20);
        CHECK(fabs(radio.level(500, 120, 280) - 2048) < 60);
        CHECK(radio.level(1000, 0, 2000) < 60);
        CHECK(bus.take() == "Pp");
    }
    // Over speech too; and keyed again while it waits, there is only the one after that
    fresh(); cos(true); talk(300, 0); radio.clear(); cos(false); talk(1000, 0); ended(false, false); run(1500);
    CHECK(fabs(radio.level(500, 120, 280) - 2048) < 60 && radio.ms() == 1000);
    fresh(); cos(true); talk(300, 0); radio.clear(); cos(false); talk(60, 0); cos(true); talk(400, 0);
    CHECK(radio.peak(0, 2000) == 0);
    cos(false); talk(400, 0); CHECK(fabs(radio.level(500, 580, 740) - 2048) < 60);

    // Duplex: what is received is played too. One tone, for our own transmission
    fresh(); cos(true); play(1000); cos(false); play(40); run(1500);
    CHECK(near(500)); 

    // Only monitored, nobody hears it: a tone of its own (duplex too). A linked station 
    // has the same one as ever. As soon as one of them hears it, it's the first one.
    unsigned listeners = 0;
    links = 2; radio.setListenerCounter([&]() { return listeners; });
    radio.setCourtesyTone(LineRadio::COURTESY_MONITOR, "(1500,0,200,2048)");
    fresh(); cos(true); run(500); cos(false); run(1500);
    CHECK(near(1500)); CHECK(bus.take() == "Pp");
    fresh(); cos(true); play(1000); cos(false); play(40); run(1500);
    CHECK(near(1500));
    fresh(); play(1000); run(1500);
    CHECK(near(1000));
    listeners = 1; fresh(); cos(true); run(500); cos(false); run(1500);
    CHECK(near(500));
    links = listeners = 0; fresh(); cos(true); run(500); cos(false); run(1500);
    CHECK(near(2000));
    radio.setListenerCounter(nullptr);

    // The sound card plays it itself: COS keys the transmitter at once and holds it, without 
    // any audio from here. One tone, for our own transmission.
    radio.setHardwareSidetone(true); radio.switched.clear();
    for (unsigned n : { 0, 1 }) {
        links = listeners = n;
        fresh(); cos(true); CHECK(bus.take() == "P"); run(3000);
        CHECK(radio.ms() == 0 && bus.take() == ""); cos(false); run(1500);
        CHECK(near(n ? 500 : 2000)); CHECK(bus.take() == "p");
    }
    CHECK(radio.switched == "1010");
    // Somebody else stops talking during it: still keyed, and no tone before the end
    fresh(); cos(true); play(500); ended(true, true); run(1000);
    CHECK(radio.ms() == 0); CHECK(bus.take() == "P"); cos(false); run(1500);
    CHECK(near(500)); CHECK(bus.take() == "p");
    // Without courtesy tones there is only the hang time; and keyed again in it
    radio.setCourtesyEnabled(false);
    fresh(); cos(true); run(1000); cos(false); run(100); CHECK(bus.take() == "P"); 
    cos(true); run(1000); CHECK(bus.take() == ""); cos(false); run(1500);
    CHECK(radio.ms() == 0); CHECK(bus.take() == "p");
    radio.setCourtesyEnabled(true);
    // Turned off while keyed: let go
    fresh(); cos(true); run(500); radio.setHardwareSidetone(false); run(1500);
    CHECK(bus.take() == "Pp"); cos(false);

    // Something played with nothing linked (an announcement): no tone
    links = 0; fresh(); play(1000); run(1500);
    CHECK(radio.ms() == 0); CHECK(bus.take() == "Pp");

    // Keyed again before the tone: only the one after the second time
    fresh(); cos(true); run(300); cos(false); run(60); cos(true); run(500); 
    CHECK(radio.ms() == 0); 
    CHECK(bus.take() == "Pp");
    cos(false); run(1500);
    CHECK(near(2000));

    // Off: nothing, and the transmitter isn't keyed for our own transmissions
    radio.setCourtesyEnabled(false);
    links = 1; fresh();
    cos(true); run(300); cos(false); run(1500);
    CHECK(radio.ms() == 0); CHECK(bus.take() == "");
    play(500); run(1500);
    CHECK(radio.ms() == 0); CHECK(bus.take() == "Pp");

    // An empty one is silent, the others aren't
    radio.setCourtesyEnabled(true);
    radio.setCourtesyTone(LineRadio::COURTESY_LOCAL, "");
    fresh(); cos(true); run(300); cos(false); run(1500);
    CHECK(radio.ms() == 0); CHECK(bus.take() == "");
    play(500); run(1500);
    CHECK(near(1000));

    // Up to four frequencies together, each at the level asked for
    auto tone = [&](const char* seq) {
        radio.setCourtesyTone(LineRadio::COURTESY_LOCAL, seq);
        fresh(); cos(true); run(300); cos(false); run(2500);
    };
    auto at = [&](double f, double want, unsigned a = 0, unsigned b = 200) { 
        return std::fabs(radio.level(f, a, b) - want) < 60; };
    tone("(500,400,200,2048)");
    CHECK(at(500, 2048)); CHECK(at(400, 2048)); CHECK(at(700, 0));
    tone("(500,400,50,2048)");
    CHECK(radio.ms() >= 40 && radio.ms() <= 80);
    tone("(300,500,700,1100,200,2048)");
    CHECK(at(300, 2048)); CHECK(at(500, 2048)); CHECK(at(700, 2048)); CHECK(at(1100, 2048)); CHECK(at(900, 0));
    tone("(500,200,2048)"); CHECK(near(500)); CHECK(at(500, 2048));
    // At full scale they are turned down together, not clipped
    tone("(300,500,700,1100,200,32767)");
    CHECK(at(300, 8192)); CHECK(at(1100, 8192)); CHECK(at(900, 0));
    // One after another, with silence in the pause, and starting without a click
    tone("(500,400,200,2048)(0,200,2048)(1000,0,200,2048)");
    CHECK(at(500, 2048)); CHECK(at(400, 2048)); CHECK(radio.peak(220, 380) == 0);
    // (it plays in blocks of 20 ms, and each step takes one more)
    CHECK(at(1000, 2048, 460, 640)); CHECK(at(500, 0, 460, 640));
    CHECK(abs((int)radio.pcmOut.at(0)) < 10);
    // What isn't right is left out
    CHECK(LineRadio::parseToneSeq("(500,200)(1,2,3,4,5,200,2048)()(500").empty());
}

/** What the radio hears goes to the bridge without the squelch tail. */
class Heard : public MessageConsumer {
public:
    void consume(const Message& m) override {
        if (m.getType() == Message::Type::AUDIO)
            values.push_back((int16_t)(m.body()[0] | (m.body()[1] << 8)));
    }
    unsigned count(int v) const { return std::count(values.begin(), values.end(), v); }
    vector<int> values;
};

static void squelchTrimTest(Log& log) {
    const int VOICE = 1000, TAIL = 9000;
    for (unsigned trim : { 0, 100, 200 }) {
        FakeClock clock;
        Heard heard;
        FakeRadio radio(log, clock, heard);
        radio.setCaptureDelay(trim);
        auto hear = [&](int v, unsigned blocks) {
            for (unsigned i = 0; i < blocks; i++) { 
                clock.us += 20000; radio.hear(v); radio.audioRateTick(clock.time()); } };
        auto cos = [&](bool on) {
            radio.consume(MessageEmpty::signal(on ? Message::SignalType::COS_ON : Message::SignalType::COS_OFF)); };
        // A second of voice, then a tail of 100 ms before COS ends. Twice, the second time 
        // 20 ms after the first.
        hear(0, 20);
        for (int i = 0; i < 2; i++) {
            heard.values.clear();
            cos(true); hear(VOICE, 50); hear(TAIL, 5); cos(false); hear(0, 1);
            CHECK(heard.count(TAIL) == (trim ? 0u : 5u));
            CHECK(heard.count(VOICE) == (trim == 200 ? 45u : 50u));
        }
    }
}

/** The start of a transmission is silenced, to the millisecond, with nothing delayed. */
static void startTrimTest(Log& log) {
    struct All : public MessageConsumer {
        void consume(const Message& m) override {
            if (m.getType() == Message::Type::AUDIO)
                for (unsigned i = 0; i < m.size(); i += 2)
                    pcm.push_back((int16_t)(m.body()[i] | (m.body()[i + 1] << 8)));
        }
        vector<int16_t> pcm;
    };
    // COS starts this long before the end of the block that is being captured
    for (unsigned early : { 1, 7, 20 })
        for (unsigned trim : { 0, 10, 35, 100 })
            for (unsigned delay : { 0, 100 }) {
                FakeClock clock;
                All bus;
                FakeRadio radio(log, clock, bus);
                radio.setCaptureStartTrim(trim);
                radio.setCaptureDelay(delay);
                for (int i = 0; i < 10; i++) { clock.us += 20000; radio.hear(8000); }
                // Twice: it does it for each transmission
                for (int tx = 0; tx < 2; tx++) {
                    bus.pcm.clear();
                    clock.us += (20 - early) * 1000;
                    radio.consume(MessageEmpty::signal(Message::SignalType::COS_ON));
                    clock.us += early * 1000; radio.hear(8000);
                    for (int i = 0; i < 19; i++) { clock.us += 20000; radio.hear(8000); }
                    radio.consume(MessageEmpty::signal(Message::SignalType::COS_OFF));
                    CHECK(bus.pcm.size() == 20 * 960);
                    size_t quiet = 0;
                    while (quiet < bus.pcm.size() && bus.pcm[quiet] == 0) quiet++;
                    // The block has 20 - early ms from before COS
                    const size_t want = trim ? (delay + 20 - early + trim) * 48 : tx && delay ? delay * 48 : 0;
                    CHECK(quiet >= want && quiet <= want + 2);
                    // It fades in, and then it is as it was
                    for (size_t i = quiet + 1; trim && i < quiet + 96; i++) CHECK(bus.pcm[i] >= bus.pcm[i - 1]);
                    bool same = true;
                    for (size_t i = want + 97; i < bus.pcm.size(); i++) same = same && bus.pcm[i] == 8000;
                    CHECK(same);
                }
            }
}

/** Once a DTMF digit is heard, nothing more of that transmission is sent. */
static void dtmfMuteTest(Log& log) {
    struct Out : public MessageConsumer {
        void consume(const Message& m) override {
            if (m.getType() == Message::Type::AUDIO) blocks++;
            else if (m.isSignal(Message::SignalType::DTMF_PRESS)) digits += (char)((const PayloadDtmfPress*)m.body())->symbol;
            else if (m.isSignal(Message::SignalType::RADIO_UNKEY)) { if (!unkeys++) blocksAtUnkey = blocks; }
        }
        unsigned blocks = 0, unkeys = 0, blocksAtUnkey = 0;
        string digits;
    };
    for (bool mute : { false, true })
        for (unsigned delay : { 0, 100 }) {
            FakeClock clock;
            Out out;
            FakeRadio radio(log, clock, out);
            radio.setDtmfMute(mute);
            radio.setCaptureDelay(delay);
            double t = 0;
            auto hear = [&](double low, double high, unsigned blocks) {
                for (unsigned b = 0; b < blocks; b++) {
                    int16_t pcm[960];
                    for (int16_t& s : pcm) {
                        s = (int16_t)(6000 * (sin(6.283185307 * low * t) + sin(6.283185307 * high * t)));
                        t += 1.0 / 48000;
                    }
                    clock.us += 20000; radio.hearBlock(pcm); radio.audioRateTick(clock.time());
                }
            };
            // Twice: the mute is for one transmission
            for (int tx = 0; tx < 2; tx++) {
                out = Out();
                radio.consume(MessageEmpty::signal(Message::SignalType::COS_ON));
                hear(300, 400, 25);                                             // voice
                hear(697, 1477, 5); hear(0, 0, 5); hear(770, 1336, 5);          // 3 5
                hear(300, 400, 25);
                radio.consume(MessageEmpty::signal(Message::SignalType::COS_OFF));
                hear(0, 0, 5);
                CHECK(out.digits == "35");
                if (mute) {
                    // What was before the digit, and at most 60 ms of it
                    CHECK(out.blocks >= 25 && out.blocks <= 28);
                    CHECK(out.unkeys >= 2 && out.blocksAtUnkey == out.blocks);
                }
                else 
                    CHECK(out.blocks == 65);
            }
        }
}

/** What is received goes through the filter, which starts over with each transmission. */
static void captureFilterTest(Log& log) {
    struct Half : public amp::AudioFilter {
        Half(int& r) : resets(r) { }
        void reset() override { resets++; }
        void process(int16_t* p, unsigned n) override { for (unsigned i = 0; i < n; i++) p[i] /= 2; }
        int& resets;
    };
    int resets = 0;
    FakeClock clock;
    Heard heard;
    FakeRadio radio(log, clock, heard);
    auto send = [&]() {
        heard.values.clear();
        radio.consume(MessageEmpty::signal(Message::SignalType::COS_ON));
        for (int i = 0; i < 10; i++) { clock.us += 20000; radio.hear(1000); radio.audioRateTick(clock.time()); }
        radio.consume(MessageEmpty::signal(Message::SignalType::COS_OFF));
        for (int i = 0; i < 50; i++) { clock.us += 20000; radio.hear(0); radio.audioRateTick(clock.time()); }
    };
    send(); CHECK(heard.count(1000) == 10);
    radio.setCaptureFilter(make_unique<Half>(resets));
    send(); CHECK(heard.count(500) == 10); CHECK(heard.count(1000) == 0); CHECK(resets == 1);
    send(); CHECK(heard.count(500) == 10); CHECK(resets == 2);
    radio.setCaptureFilter(nullptr);
    send(); CHECK(heard.count(1000) == 10);
}

/** What is sent on is never over the limiter's ceiling, and what is under it is only 1 ms later. */
static void captureLimiterTest(Log& log) {
    struct Audio : public MessageConsumer {
        void consume(const Message& m) override {
            if (m.getType() == Message::Type::AUDIO)
                for (unsigned i = 0; i < m.size(); i += 2)
                    pcm.push_back((int16_t)(m.body()[i] | m.body()[i + 1] << 8));
        }
        vector<int16_t> pcm;
    } out;
    FakeClock clock;
    FakeRadio radio(log, clock, out);
    radio.setCaptureLimiter(-2.0f);
    const int ceiling = 26028;      // 32768 * 10^(-2/20)
    auto send = [&](double amp, double hz, bool square) {
        vector<int16_t> in;
        out.pcm.clear();
        radio.consume(MessageEmpty::signal(Message::SignalType::COS_ON));
        for (int b = 0; b < 25; b++) {
            int16_t block[960];
            for (int i = 0; i < 960; i++) {
                // Quiet, and loud all at once after 200 ms
                const double s = sin(2 * M_PI * hz * (b * 960 + i) / 48000) * (b < 10 ? 3000 : amp);
                block[i] = square ? (s >= 0 ? 32767 : -32768) : (int16_t)lround(s);
                in.push_back(block[i]);
            }
            clock.us += 20000; radio.hearBlock(block); radio.audioRateTick(clock.time());
        }
        radio.consume(MessageEmpty::signal(Message::SignalType::COS_OFF));
        for (int i = 0; i < 50; i++) { clock.us += 20000; radio.hear(0); radio.audioRateTick(clock.time()); }
        return in;
    };
    auto peak = [&]() { int p = 0; for (int16_t v : out.pcm) p = max(p, abs((int)v)); return p; };
    for (double hz : { 100.0, 1000.0, 7000.0 }) {
        send(32767, hz, false); 
        CHECK(out.pcm.size() == 25 * 960 && peak() <= ceiling && peak() > ceiling * 0.97);
        send(32767, hz, true); 
        CHECK(peak() <= ceiling);
    }
    // Under it nothing changes, and nothing is left of the loud one before
    const vector<int16_t> in = send(25900, 1000, false);
    CHECK(out.pcm.size() == in.size());
    bool same = true;
    for (size_t i = 0; i < out.pcm.size(); i++)
        same = same && out.pcm[i] == (i < 48 ? 0 : in[i - 48]);
    CHECK(same);
}

/** The audio processing: what is received goes through it, and so does all that is played. */
static void audioProcessingTest(Log& log) {
    // Its audio processing: twice as loud, and it counts
    struct Louder : public amp::RadioAudio {
        bool isRxOn() const override { return on; }
        void rxStart(uint32_t) override { starts++; }
        void rxBefore(float*, unsigned) override { }
        void rxAfter(float* p, unsigned n) override { for (unsigned i = 0; i < n; i++) p[i] *= 2; }
        bool rxForDtmf(int16_t*, unsigned) override { return false; }
        bool isTxOn() const override { return on; }
        void txStart(uint32_t) override { starts++; }
        void txProcess(int16_t* p, unsigned n) override { blocks++; for (unsigned i = 0; i < n; i++) p[i] *= 2; }
        void outStart() override { outs++; }
        void outProcess(int16_t* p, unsigned n) override { for (unsigned i = 0; i < n; i++) p[i] /= 2; }
        bool on = true;
        int starts = 0, blocks = 0, outs = 0;
    } louder;
    Heard heard;
    FakeClock clock;
    FakeRadio radio(log, clock, heard);
    radio.setCaptureLimiter(-2.0f);
    radio.setAudio(&louder);
    auto send = [&](int16_t value) {
        heard.values.clear();
        radio.consume(MessageEmpty::signal(Message::SignalType::COS_ON));
        for (int i = 0; i < 10; i++) { clock.us += 20000; radio.hear(value); radio.audioRateTick(clock.time()); }
        radio.consume(MessageEmpty::signal(Message::SignalType::COS_OFF));
        for (int i = 0; i < 50; i++) { clock.us += 20000; radio.hear(0); radio.audioRateTick(clock.time()); }
    };
    // (the limiter is after it, and nothing goes around)
    send(1000); CHECK(heard.count(2000) >= 9 && louder.starts == 1);
    send(20000); CHECK(heard.count(20000) == 0 && heard.count(-25536) == 0 && louder.starts == 2);
    for (int v : heard.values) CHECK(v >= 0 && v <= 26028);
    louder.on = false;
    send(1000); CHECK(heard.count(1000) >= 9);
    radio.setAudio(nullptr);
    send(1000); CHECK(heard.count(1000) >= 9);
}

int main(int, const char**) {
    Log log([](const char*, const char*, const char*) { });
    signalInTest(log);
    signalOutTest(log);
    togetherTest(log);
    courtesyTest(log);
    squelchTrimTest(log);
    startTrimTest(log);
    dtmfMuteTest(log);
    captureFilterTest(log);
    captureLimiterTest(log);
    audioProcessingTest(log);
    cout << (failures ? "FAILED" : "signal and courtesy tests passed") << endl;
    return failures ? 1 : 0;
}
