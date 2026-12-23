/*
 The DTMF digits that DtmfDecoder hears, and what it doesn't take for one.
 */
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <random>
#include <string>
#include <vector>

#include "DtmfDecoder.h"

using namespace std;
using namespace kc1fsz;

static int failures = 0;
static const string ALL = "123A456B789C*0#D";

struct Cond {
    const char* name;
    // Of the stronger tone, and the high tone over the low one
    double dbfs = -20, twist = 0;
    double snr = 40, clip = 32767, onMs = 100, offMs = 100, echo = 0, offTune = 0;
};

static string hear(const vector<double>& audio) {
    amp::DtmfDecoder d;
    string r;
    int16_t b[80];
    for (size_t i = 0; i + 80 <= audio.size(); i += 80) {
        for (unsigned k = 0; k < 80; k++)
            b[k] = (int16_t)clamp(audio[i + k], -32767.0, 32767.0);
        if (char c = d.process(b))
            r += c;
    }
    return r;
}

static string send(const Cond& c, const string& digits, mt19937& rnd) {
    static const double LOW[4] = { 697, 770, 852, 941 }, HIGH[4] = { 1209, 1336, 1477, 1633 };
    uniform_real_distribution<double> u(0, 1);
    normal_distribution<double> noise(0, pow(10, (c.dbfs - c.snr) / 20) * 32767 / 1.414);
    const double top = pow(10, c.dbfs / 20) * 32767;
    const double low = c.twist > 0 ? top * pow(10, -c.twist / 20) : top;
    const double high = c.twist < 0 ? top * pow(10, c.twist / 20) : top;
    vector<double> a((size_t)(1600 + u(rnd) * 160));
    for (char d : digits) {
        const size_t k = ALL.find(d);
        const double p = u(rnd) * 6.28, q = u(rnd) * 6.28, w = 2 * M_PI * (1 + c.offTune) / 8000;
        for (int i = 0; i < c.onMs * 8; i++)
            a.push_back(low * sin(w * LOW[k / 4] * i + p) + high * sin(w * HIGH[k % 4] * i + q));
        a.resize(a.size() + (size_t)((c.offMs + u(rnd) * 10) * 8));
    }
    a.resize(a.size() + 1600);
    for (size_t i = a.size() - 1; c.echo > 0 && i >= 300; i--)
        a[i] += c.echo * a[i - 300];
    for (double& x : a)
        x = clamp(x + noise(rnd), -c.clip, c.clip);
    return hear(a);
}

int main(int, const char**) {
    mt19937 rnd(1);
    // Each digit, with repeats
    const string digits = "*355553#112233AABBCC4567890D**00##";
    for (const Cond& c : vector<Cond> { { "normal" }, { "loud", -3 }, { "quiet", -42 },
        { "high tone +3 dB", -10, 3 }, { "high tone +8 dB", -10, 8 }, { "low tone +9 dB", -10, -9 },
        { "noise", -20, 0, 12 }, { "clipped", -3, 3, 40, 8000 }, { "fast", -20, 0, 40, 32767, 50, 50 },
        { "echo", -20, 5, 30, 32767, 100, 100, 0.3 }, 
        { "1.5% high", -20, 0, 40, 32767, 100, 100, 0, 0.015 }, { "1.5% low", -20, 0, 40, 32767, 100, 100, 0, -0.015 },
        { "held", -20, 0, 40, 32767, 2000, 100 } })
        for (int i = 0; i < 20; i++) {
            const string r = send(c, digits, rnd);
            if (r != digits) {
                printf("FAIL %s: %s\n", c.name, r.c_str());
                failures++;
                break;
            }
        }
    // Not digits: too short, noise, one tone, and a chord of harmonics as a voice has
    if (!send({ "short", -20, 0, 40, 32767, 15, 100 }, digits, rnd).empty()) {
        printf("FAIL 15 ms is too short\n");
        failures++;
    }
    normal_distribution<double> g(0, 4000);
    vector<double> noise(80000), tone(80000), voice(80000);
    for (size_t i = 0; i < noise.size(); i++) {
        noise[i] = g(rnd);
        tone[i] = 8000 * sin(2 * M_PI * 697 * i / 8000);
        const double f = 90 + 160.0 * i / voice.size();
        for (int h = 1; h < 14; h++)
            voice[i] += 2500 * sin(2 * M_PI * f * h * i / 8000);
    }
    for (const auto& a : { noise, tone, voice })
        if (const string r = hear(a); !r.empty()) {
            printf("FAIL heard %s where there is none\n", r.c_str());
            failures++;
        }
    printf(failures ? "%d failed\n" : "DTMF decoder tests passed\n", failures);
    return failures ? 1 : 0;
}
