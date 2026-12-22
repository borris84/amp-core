#include <iostream>
#include <cmath> 
#include <ctime>
#include <fstream>
#include <cassert>
#include <ctime>
#include <unistd.h>

#include "kc1fsz-tools/Log.h"
#include "kc1fsz-tools/StdPollTimer.h"
#include "kc1fsz-tools/StdPollTimer.h"
#include "kc1fsz-tools/linux/StdClock.h"
#include "kc1fsz-tools/fixedqueue.h"
#include "kc1fsz-tools/NetUtils.h"
#include "kc1fsz-tools/fixed_math.h"

#include "itu-g711-codec/codec.h"
#include "itu-g711-plc/Plc.h"
#include "amp/Resampler.h"
#include "amp/SequencingBufferStd.h"

#include "Message.h"
#include "IAX2FrameFull.h"
#include "BridgeCall.h"
#include "Bridge.h"
#include "NullConsumer.h"
#include "KerchunkFilter.h"
#include "LineIAX2.h"
#include "voter/VoterUtil.h"
#include "TestUtil.h"
#include "dsp_util.h"
#include "WebUi.h"
#include "LineRadio.h"

using namespace std;
using namespace kc1fsz;

static void bufferTest1() {
    uint8_t packet[32] = { 1, 4, 1, 2, 3, 4, 2, 2, 1, 1, 4, 0 };
    uint8_t buf[32];
    assert(extractIE_raw(packet, 10, 1, buf, 32) == 4);
    assert(extractIE_raw(packet, 10, 2, buf, 32) == 2);
    assert(extractIE_raw(packet, 12, 4, buf, 32) == 0);
}

static void timerTest1() {

    StdClock clock;
    StdPollTimer timer2ms(clock, 20000);

    timer2ms.reset();
    // Wait until the next 20ms tick to get aligned
    while (!timer2ms.poll()) {
    }
    timespec t1;
    clock_gettime(CLOCK_MONOTONIC, &t1);
    uint64_t startus = t1.tv_sec * 1000000 + t1.tv_nsec / 1000;
    // Wait until the 20ms tick
    while (!timer2ms.poll()) {
    }
    clock_gettime(CLOCK_MONOTONIC, &t1);
    uint64_t endus = t1.tv_sec * 1000000 + t1.tv_nsec / 1000;
    uint64_t diff = endus - startus;
    assert(diff > 19000 && diff < 21000); 

    // Show that the time stays constant until the poll rolls it
    uint64_t p0 = timer2ms.getCurrentIntervalUs();
    sleep(1);
    uint64_t p1 = timer2ms.getCurrentIntervalUs();
    // Even though we slept for a full second, the time is still the same
    assert(p0 == p1);
    assert(timer2ms.poll());
    uint64_t p2 = timer2ms.getCurrentIntervalUs();
    diff = p2 - p0;
    // Even though we slept for a whole second, the time has only advanced by 20ms
    assert(diff > 19000 && diff < 21000); 
}

static void timerTest2() {

    StdClock clock;
    StdPollTimer timer20ms(clock, 20000);

    timer20ms.reset();
    // Wait until the next 20ms tick to get aligned
    while (!timer20ms.poll()) {
    }
    // Now that the poll has happened the time left should be large
    assert(timer20ms.usLeftInInterval() > 19000);

    timespec t1;
    clock_gettime(CLOCK_MONOTONIC, &t1);
    uint64_t startus = t1.tv_sec * 1000000 + t1.tv_nsec / 1000;
    // Wait until the 20ms tick
    while (!timer20ms.poll()) {
    }
    clock_gettime(CLOCK_MONOTONIC, &t1);
    uint64_t endus = t1.tv_sec * 1000000 + t1.tv_nsec / 1000;
    uint64_t diff = endus - startus;
    assert(diff > 19000 && diff < 21000); 

    // Show that the time stays constant until the poll rolls it
    uint64_t p0 = timer20ms.getCurrentIntervalUs();
    sleep(1);
    uint64_t p1 = timer20ms.getCurrentIntervalUs();
    // Even though we slept for a full second, the time is still the same
    assert(p0 == p1);
    // Just before the poll the time left should be nothing
    assert(timer20ms.usLeftInInterval() == 0);
    assert(timer20ms.poll());
    uint64_t p2 = timer20ms.getCurrentIntervalUs();
    diff = p2 - p0;
    // Even though we slept for a whole second, the time has only advanced by 20ms
    assert(diff > 19000 && diff < 21000); 
}

static void clockTest1() {
    StdClock clock;
    uint32_t a = clock.time();
    sleep(1);
    uint32_t b = clock.time();
    uint32_t diff = b - a;
    assert(diff > 990 && diff < 1100);
}

static void frameTest1() {
    
    MessageCarrier frame0(Message::Type::AUDIO, 1, 2, (uint8_t*)"1", 0, 0);
    MessageCarrier frame1(Message::Type::TEXT, 1, 2, (uint8_t*)"1", 0, 0);

    MessageCarrier flSpace[4];
    fixedqueue<MessageCarrier> fl(flSpace, 4);

    fl.push(frame0);
    fl.push(frame1);
    assert(fl.size() == 2);
    fl.pop();
    assert(fl.size() == 1);
    fl.pop();
    assert(fl.size() == 0);
}

void pack1() {
    uint8_t d[] = { 0x01, 0x02 };
    assert(unpack_int16_le(d) == 0x0201);
}

static void resampler_1() {
    amp::Resampler resampler;
}

static void testRound() {
    assert(amp::SequencingBufferStd<MessageCarrier>::roundDownToTick(6755, 20) == 6740);
    assert(amp::SequencingBufferStd<MessageCarrier>::roundDownToTick(6752, 20) == 6740);
    assert(amp::SequencingBufferStd<MessageCarrier>::roundDownToTick(6740, 20) == 6740);
    assert(amp::SequencingBufferStd<MessageCarrier>::roundDownToTick(6779, 20) == 6760);
}

static void sizeCheck1() {
    cout << "LineIAX2::Call   " << sizeof(LineIAX2::Call) << endl;
    cout << "Message          " << sizeof(Message) << endl;
    cout << "Message x 64     " << sizeof(Message) * 64 << endl;
    cout << "BridgeCall       " << sizeof(amp::BridgeCall) << endl;
    cout << "BridgeIn         " << sizeof(amp::BridgeIn) << endl;
    cout << "SequencingBuffer " << sizeof(amp::SequencingBufferStd<MessageCarrier>) << endl;
    cout << "KerchunkFilter   " << sizeof(KerchunkFilter) << endl;
    cout << "Resampler        " << sizeof(amp::Resampler) << endl;
    cout << "Plc              " << sizeof(Plc) << endl;
    cout << "BridgeOut        " << sizeof(BridgeOut) << endl;
}

static void snprintfCheck() {
    char target[8];
    // NOTE: This line will generate a compiler warning normally
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wformat-truncation"
    snprintf(target, 8, "%s", "01234567");
#pragma GCC diagnostic pop
    // Notice that the result was shortened and null-terminated
    assert(strlen(target) == 7);
    assert(target[7] == 0);
}

static void fixedMath1() {

    int16_t a = 0.5f * 32767.0f;
    float scale = 0.5;
    int16_t scaleFixed = scale * 32767.0;

    // Existing way
    int16_t b = (float)a * scale;
    // Fixed way
    int16_t c = mult(a, scaleFixed);
    assert(b == c);

    scale = 1.0f / 3.0f;
    scaleFixed = scale * 32767.0;
    // Existing way
    b = (float)a * scale;
    // Fixed way
    c = mult(a, scaleFixed);
    // It will be close
    assert(abs(b - c) < 2);

    scale = 1.0f / 250.0f;
    scaleFixed = scale * 32767.0;
    // Existing way
    b = (float)a * scale;
    // Fixed way
    c = mult(a, scaleFixed);
    // It will be close
    assert(abs(b - c) < 2);

    // Reciprocal test
    scale = 1.0f / 2.0f;
    scaleFixed = scale * 32767.0;
    int16_t recip = 0x7fff / 3;
    // Fixed way
    c = mult(recip, scaleFixed);
}

// Large structure kept off stack
static const unsigned callCount = 1024;
static amp::BridgeCall callSpace[callCount];

static void speedTest1() {

    Log log;
    StdClock clock;
    LogConsumer nullCons([](const Message& frame) {
        /*
        if (frame.getDestCallId() == 21) {
            // FFT analysis
            cf32 fftIn[160];
            cf32 fftOut[160];
            const uint8_t* p = frame.body();
            for (unsigned i = 0; i < 160; i++, p += 2) {
                int16_t sample = unpack_int16_le(p);
                fftIn[i] = cf32((float)sample / 32767.0, 0);
            }
            simpleDFT(fftIn, fftOut, 160);
            int gotBucket = maxMagIdx(fftOut, 0, 80);
            cout << "Output freq/mag " << 8000 * gotBucket / 160  << " " 
                << fftOut[gotBucket].mag() << endl;
            cout << "  -1 " << fftOut[gotBucket - 1].mag() << endl;
            cout << "     " << fftOut[gotBucket].mag() << endl;
            cout << "  +1 " << fftOut[gotBucket + 1].mag() << endl;
        }
        */
    });

    unsigned bridgeLineId = 10;
    amp::Bridge bridge(log, log, clock, nullCons,  amp::BridgeCall::Mode::NORMAL,
        bridgeLineId, 0, 0, 0, 1, 0, 0, callSpace, callCount);
    bridge.setLocalNodeNumber("1000");

    unsigned lineId = 1;

    // Start some calls
    for (unsigned i = 0; i < callCount; i++) {
        unsigned callId = 20 + i;
        PayloadCallStart payload;
        payload.codec = CODECType::IAX2_CODEC_SLIN_8K;
        payload.bypassJitterBuffer = true;
        payload.startMs = clock.time();
        strcpyLimited(payload.localNumber, "1000", sizeof(payload.localNumber));
        strcpyLimited(payload.remoteNumber, "2000", sizeof(payload.remoteNumber));
        payload.originated = false;
        MessageWrapper msg(Message::Type::SIGNAL, Message::SignalType::CALL_START, 
            sizeof(payload), (const uint8_t*)&payload, 0, clock.time());
        msg.setSource(lineId, callId);
        msg.setDest(bridgeLineId, Message::UNKNOWN_CALL_ID);
        bridge.consume(msg);
    }

    // Generate some audio 
    uint8_t audio[320];
    float sampleRate = 8000;
    float omega = 2.0f * 3.1415926f * 400.0f / sampleRate;
    float phi = 0;
    uint8_t* p = audio;
    for (unsigned i = 0; i < 160; i++, p += 2) {
        int16_t sample = std::cos(phi) * 32767.0;
        pack_int16_le(sample, p);
        phi += omega;
    }

    // FFT analysis
    {
        cf32 fftIn[160];
        cf32 fftOut[160];
        p = audio;
        for (unsigned i = 0; i < 160; i++, p += 2) {
            int16_t sample = unpack_int16_le(p);
            fftIn[i] = cf32((float)sample / 32767.0, 0);
        }
        simpleDFT(fftIn, fftOut, 160);
        int gotBucket = maxMagIdx(fftOut, 0, 80);
        cout << "Input freq/mag " << 8000 * gotBucket / 160  << " " 
            << fftOut[gotBucket].mag() << endl;
    }

    MessageWrapper voice(Message::Type::AUDIO, CODECType::IAX2_CODEC_SLIN_8K, 
        160 * 2, audio, 1000, 1000);
    voice.setSource(lineId, 20);
    voice.setDest(bridgeLineId, Message::UNKNOWN_CALL_ID);
    bridge.consume(voice);

    nullCons.reset();
    uint64_t startUs = clock.timeUs();
    // Tick
    bridge.audioRateTick(1000);
    uint64_t endUs = clock.timeUs();
    cout << "Time (us) " << (endUs - startUs) << endl;
    cout << "Count     " << nullCons.getCount() << endl;

    //bridge.audioRateTick(1020);
    //bridge.audioRateTick(1040);
}

static void lambaTest1() {

    unsigned a = 8;
    std::function<void()> l0;
    l0 = [&b = a]() { 
        assert(b == 8);
        b = 10;
        assert(b == 10);
    };
    // Fire the lambda
    l0();
    assert(a == 10);
}

static int compareWrap8(uint8_t a, uint8_t b) {
    if (a == b)
        return 0;
    else if (a < 0x80) {
        if (b > a && b < a + 0x80)
            return -1;
        else 
            return 1;
    } else {
        if (b < a && b > a - 0x80)
            return 1;
        else
            return -1;
    }
}

static void wrapTest1() {
    assert(compareWrap8(7, 8) == -1);
    for (unsigned i = 0; i < 256; i++)
        assert(compareWrap8(254 + i, 8 + i) == -1);
    assert(compareWrap8((uint8_t)(254 + 128), 8 + 128) == -1);
    for (unsigned i = 0; i < 256; i++)
        assert(compareWrap8(8 + i, 7 + i) == 1);
}

static void crcTest1() { 
    uint32_t r1 = VoterUtil::crc32("IzzyHenry");
    assert(r1 == 3749699513);
}

static void iaxParseTest1() {
    {
        IAXURIParameters p = parseIAXURI("r");
        assert(!p.valid);
    }
    {
        IAXURIParameters p = parseIAXURI("iax:radio@host:4569/100,a");
        assert(p.valid);
        assert(strcmp(p.username, "radio") == 0);
        assert(strcmp(p.hostname, "host") == 0);
        assert(p.port == 4569);
    }
    {
        IAXURIParameters p = parseIAXURI("iax:host");
        assert(p.valid);
        assert(strcmp(p.username, "") == 0);
        assert(strcmp(p.hostname, "host") == 0);
        assert(p.port == 4569);
        assert(strcmp(p.password, "") == 0);
    }
    {
        IAXURIParameters p = parseIAXURI("iax:host:1");
        assert(p.valid);
        assert(strcmp(p.username, "") == 0);
        assert(strcmp(p.hostname, "host") == 0);
        assert(p.port == 1);
        assert(strcmp(p.password, "") == 0);
    }
    {
        IAXURIParameters p = parseIAXURI("iax:host/1,s");
        assert(p.valid);
        assert(strcmp(p.username, "") == 0);
        assert(strcmp(p.hostname, "host") == 0);
        assert(p.port == 4569);
        assert(strcmp(p.number, "1") == 0);
        assert(strcmp(p.password, "s") == 0);
    }
    {
        IAXURIParameters p = parseIAXURI("iax: host /1 ,s");
        assert(p.valid);
        assert(strcmp(p.username, "") == 0);
        assert(strcmp(p.hostname, "host") == 0);
        assert(p.port == 4569);
        assert(strcmp(p.number, "1") == 0);
        assert(strcmp(p.password, "s") == 0);
    }
}

static void parseTest1() {
    {
        vector<pair<string,string>> r = WebUi::parseFavorites("a:1, b:2, c:\"3,4:5\"");
        assert(r.size() == 3);
        assert(r.at(0).first == "a");
        assert(r.at(0).second == "1");
        assert(r.at(1).first == "b");
        assert(r.at(2).second == "3,4:5");
    }
    {
        vector<pair<string,string>> r = WebUi::parseFavorites("a:1,");
        assert(r.size() == 1);
    }
}

static void courtesyToneTest() {
    vector<LineRadio::ToneStep> steps = LineRadio::parseToneSeq("(0,0,250,2048)t(800,0,200,2048)(400,0,200,2048)");
    assert(steps.size() == 3);
    assert(steps.at(1).freq[0] == 800);
    assert(steps.at(1).freq[1] == 0);
    assert(steps.at(1).durMs == 200);
    assert(steps.at(1).amp == 2048);
}

int main(int, const char**) {
    crcTest1();
    wrapTest1();
    lambaTest1();
    //speedTest1();
    fixedMath1();
    sizeCheck1();
    snprintfCheck();
    testRound();
    resampler_1();
    pack1();
    bufferTest1();
    clockTest1();
    timerTest1();
    timerTest2();
    frameTest1();
    iaxParseTest1();
    parseTest1();
    courtesyToneTest();
    return 0;
}
