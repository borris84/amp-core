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
 * An EchoLink station, for tests:
 *
 *   echolink-station-test <our ip> <hub ip> <call> <seconds> <tone Hz> [script]
 *
 * Listens on <our ip>:5198/5199 (EchoLink's ports: each station needs an
 * address of its own), answers the hub's SDES with its own, and follows the
 * script, "<sec>:<action>" separated by commas:
 *   connect       send an SDES (the hub lets us in, or says BYE)
 *   talk=on|off   send the tone (80 ms packets of 4 GSM frames)
 *   chat=<text>   send chat text ("_" is a space)
 *   bye           say goodbye
 * Prints what happens: CONNECTED, BYE, INFO <text>, CHAT <from> <text>, and
 * every 500 ms "RX <ms> <dB at the tone of each station in TONES> <dB of all>"
 * (TONES: comma-separated Hz, from the environment; default the own tone).
 * The levels at the tones are of a sine's peak (a full-scale sine is 0 dB).
 * TONE_DBFS: the peak level of the tone that is sent (default 10000, -10.3 dBFS).
 * RAW=<prefix> keeps the GSM frames received and sent in
 * <prefix>.rx and <prefix>.tx; "--decode <file>" prints the level of such a
 * file, per 500 ms.
 */
#include <arpa/inet.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>
#include <string>
#include <vector>

#include "RtcpPackets.h"
#include "Transcoder_GSM.h"

using namespace std;
using namespace kc1fsz;
using namespace kc1fsz::amp;

static int udp(const char* ip, int port) {
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    sockaddr_in a {};
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    inet_pton(AF_INET, ip, &a.sin_addr);
    if (bind(fd, (sockaddr*)&a, sizeof(a)) != 0) {
        fprintf(stderr, "can't bind %s:%d\n", ip, port);
        exit(1);
    }
    fcntl(fd, F_SETFL, O_NONBLOCK);
    return fd;
}

static double nowSec() {
    using namespace std::chrono;
    static const auto t0 = steady_clock::now();
    return duration<double>(steady_clock::now() - t0).count();
}

struct Action { double t; string what; };

// --decode <file>: the level of the 1 kHz / 500 Hz tones in a file of GSM frames, per 500 ms
static int decodeFile(const char* path) {
    FILE* f = fopen(path, "rb");
    if (!f) return 1;
    Transcoder_GSM dec;
    uint8_t fr[33];
    vector<int16_t> all;
    while (fread(fr, 1, 33, f) == 33) {
        int16_t pcm[160];
        dec.decode(fr, 33, pcm, 160);
        all.insert(all.end(), pcm, pcm + 160);
    }
    fclose(f);
    for (size_t b = 0; b + 4000 <= all.size(); b += 4000) {
        double e = 0;
        for (size_t i = 0; i < 4000; i++) e += (double)all[b + i] * all[b + i];
        printf("%zu ms: %.1f dBFS\n", b / 8, 10 * log10(e / 4000 / (32768.0 * 32768.0) * 2 + 1e-12));
    }
    return 0;
}

int main(int argc, const char** argv) {
    if (argc == 3 && string(argv[1]) == "--decode")
        return decodeFile(argv[2]);
    if (argc < 6) {
        fprintf(stderr, "usage: %s <our ip> <hub ip> <call> <seconds> <tone Hz> [script]\n", argv[0]);
        return 2;
    }
    const char* ourIp = argv[1];
    const char* hubIp = argv[2];
    const string call = argv[3];
    const double seconds = atof(argv[4]);
    const double toneHz = atof(argv[5]);
    vector<Action> script;
    if (argc > 6) {
        stringstream ss(argv[6]);
        string item;
        while (getline(ss, item, ',')) {
            const size_t c = item.find(':');
            if (c != string::npos)
                script.push_back({ atof(item.substr(0, c).c_str()), item.substr(c + 1) });
        }
    }
    const unsigned version = 3;
    const string phone = "08:30";
    const int hubPort = getenv("HUB_PORT") ? atoi(getenv("HUB_PORT")) : 5198;
    const int ourPort = getenv("OUR_PORT") ? atoi(getenv("OUR_PORT")) : 5198;
    const double toneAmp = getenv("TONE_DBFS") ? 32767.0 * pow(10.0, atof(getenv("TONE_DBFS")) / 20.0) : 10000.0;
    vector<double> tones;
    {
        stringstream ss(getenv("TONES") ? getenv("TONES") : to_string((int)toneHz));
        string t;
        while (getline(ss, t, ','))
            tones.push_back(atof(t.c_str()));
    }

    const int audioFd = udp(ourIp, ourPort), ctrlFd = udp(ourIp, ourPort + 1);
    // RAW=<prefix>: the GSM frames received and sent go to <prefix>.rx and <prefix>.tx
    FILE* rawRx = getenv("RAW") ? fopen((string(getenv("RAW")) + ".rx").c_str(), "wb") : nullptr;
    FILE* rawTx = getenv("RAW") ? fopen((string(getenv("RAW")) + ".tx").c_str(), "wb") : nullptr;
    sockaddr_in hubA {}, hubC {};
    hubA.sin_family = hubC.sin_family = AF_INET;
    inet_pton(AF_INET, hubIp, &hubA.sin_addr);
    hubC.sin_addr = hubA.sin_addr;
    hubA.sin_port = htons(hubPort);
    hubC.sin_port = htons(hubPort + 1);

    auto sendSdes = [&]() {
        uint8_t b[512];
        const unsigned n = rtcp::makeSdes(b, sizeof(b), version, call, "Test station", phone);
        sendto(ctrlFd, b, n, 0, (sockaddr*)&hubC, sizeof(hubC));
    };
    auto sendBye = [&]() {
        uint8_t b[64];
        const unsigned n = rtcp::makeBye(b, sizeof(b), version);
        sendto(ctrlFd, b, n, 0, (sockaddr*)&hubC, sizeof(hubC));
    };

    Transcoder_GSM enc, dec;
    bool talking = false, connected = false;
    uint16_t seq = 1000;
    uint64_t sampleIndex = 0;
    double nextPacket = 0, lastSdes = -100;
    // RX: decoded audio of the current 500 ms bucket
    vector<int16_t> bucket;
    unsigned packets = 0;
    unsigned bucketNo = 0;
    size_t next = 0;
    printf("Station %s at %s\n", call.c_str(), ourIp);
    fflush(stdout);

    auto flushBucket = [&](unsigned no) {
        // Levels at the tones and in all, of 4000 samples (silence if nothing came)
        vector<double> x(4000, 0.0);
        for (size_t i = 0; i < bucket.size() && i < x.size(); i++)
            x[i] = bucket[i] / 32768.0;
        printf("RX %u", no * 500);
        double all = 0;
        for (double v : x) all += v * v;
        for (double f : tones) {
            double re = 0, im = 0;
            for (size_t i = 0; i < x.size(); i++) {
                re += x[i] * cos(2 * M_PI * f * i / 8000.0);
                im += x[i] * sin(2 * M_PI * f * i / 8000.0);
            }
            // (a full-scale sine gives 0 dB)
            const double p = (re * re + im * im) / (x.size() * x.size() / 4.0);
            printf(" %.1f", p > 1e-12 ? 10 * log10(p) : -120.0);
        }
        const double rms = all / x.size() * 2.0;
        printf(" %.1f %u\n", rms > 1e-12 ? 10 * log10(rms) : -120.0, packets);
        packets = 0;
        fflush(stdout);
        bucket.clear();
    };

    while (nowSec() < seconds) {
        const double t = nowSec();
        while (next < script.size() && script[next].t <= t) {
            const string& w = script[next++].what;
            if (w == "connect") { sendSdes(); lastSdes = t; }
            else if (w == "talk=on") { talking = true; nextPacket = t; }
            else if (w == "talk=off") talking = false;
            else if (w == "bye") { sendBye(); connected = false; printf("%.1f SENT BYE\n", t); }
            else if (w.rfind("chat=", 0) == 0) {
                string text = w.substr(5);
                for (char& c : text) if (c == '_') c = ' ';
                const string m = "oNDATA" + call + ">" + text + "\r\n";
                sendto(audioFd, m.c_str(), m.size() + 1, 0, (sockaddr*)&hubA, sizeof(hubA));
            }
        }
        if (connected && t - lastSdes > 10) { sendSdes(); lastSdes = t; }
        if (talking && t >= nextPacket) {
            uint8_t gsm[rtcp::AUDIO_PAYLOAD];
            for (unsigned f = 0; f < 4; f++) {
                int16_t pcm[160];
                for (unsigned i = 0; i < 160; i++, sampleIndex++)
                    pcm[i] = (int16_t)lround(toneAmp * sin(2 * M_PI * toneHz * sampleIndex / 8000.0));
                enc.encode(pcm, 160, gsm + f * 33, 33);
            }
            uint8_t pkt[256];
            const unsigned n = rtcp::makeAudio(pkt, sizeof(pkt), version, seq++, gsm);
            if (rawTx) fwrite(gsm, 1, sizeof(gsm), rawTx);
            sendto(audioFd, pkt, n, 0, (sockaddr*)&hubA, sizeof(hubA));
            nextPacket += 0.08;
        }
        // RX buckets
        const unsigned no = (unsigned)(t / 0.5);
        if (no != bucketNo) {
            flushBucket(bucketNo);
            bucketNo = no;
        }
        pollfd fds[2] = { { audioFd, POLLIN, 0 }, { ctrlFd, POLLIN, 0 } };
        poll(fds, 2, 5);
        uint8_t b[2048];
        sockaddr_in from {};
        socklen_t fl = sizeof(from);
        ssize_t n;
        while ((n = recvfrom(ctrlFd, b, sizeof(b), 0, (sockaddr*)&from, &fl)) > 0) {
            if (rtcp::isBye(b, n)) {
                if (connected || true)
                    printf("%.1f BYE\n", nowSec());
                connected = false;
            } else if (rtcp::isSdes(b, n)) {
                string name, c, rest;
                rtcp::sdesItem(b, n, rtcp::SDES_NAME, name);
                rtcp::splitName(name, c, rest);
                if (!connected) {
                    printf("%.1f CONNECTED %s\n", nowSec(), c.c_str());
                    // (a station that is called answers with its own)
                    sendSdes();
                    lastSdes = nowSec();
                }
                connected = true;
            }
            fflush(stdout);
        }
        while ((n = recvfrom(audioFd, b, sizeof(b) - 1, 0, (sockaddr*)&from, &fl)) > 0) {
            if (n >= 6 && memcmp(b, "oNDATA", 6) == 0) {
                b[n] = 0;
                string s((const char*)b + 6);
                for (char& c : s) if (c == '\r' || c == '\n') c = '|';
                if (!s.empty() && s[0] == '|')
                    printf("%.1f INFO %s\n", nowSec(), s.c_str());
                else
                    printf("%.1f CHAT %s\n", nowSec(), s.c_str());
                fflush(stdout);
            } else if (n == (ssize_t)(rtcp::AUDIO_HEADER + rtcp::AUDIO_PAYLOAD)) {
                packets++;
                if (rawRx) fwrite(b + rtcp::AUDIO_HEADER, 1, rtcp::AUDIO_PAYLOAD, rawRx);
                for (unsigned f = 0; f < 4; f++) {
                    int16_t pcm[160];
                    if (dec.decode(b + rtcp::AUDIO_HEADER + f * 33, 33, pcm, 160))
                        bucket.insert(bucket.end(), pcm, pcm + 160);
                }
            }
        }
    }
    if (connected)
        sendBye();
    flushBucket(bucketNo);
    if (rawRx) fclose(rawRx);
    if (rawTx) fclose(rawTx);
    return 0;
}
