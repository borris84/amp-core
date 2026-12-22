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
        return PlayStatus::STATUS_OK;
    }
    int hz() const { return samples ? (int)std::lround(crossings / 2.0 / (samples / 48000.0)) : 0; }
    int ms() const { return samples / 48; }
    void clear() { crossings = samples = 0; }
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

    // Duplex: what is received is played too. One tone, for our own transmission
    fresh(); cos(true); play(1000); cos(false); play(40); run(1500);
    CHECK(near(500)); 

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
}

int main(int, const char**) {
    Log log([](const char*, const char*, const char*) { });
    signalInTest(log);
    signalOutTest(log);
    togetherTest(log);
    courtesyTest(log);
    cout << (failures ? "FAILED" : "signal and courtesy tests passed") << endl;
    return failures ? 1 : 0;
}
