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
/*
 The voices that are installed in macOS (AVSpeechSynthesizer), which speak into memory, 
 not to a sound device. The main thread has to run its run loop: that is where 
 AVSpeechSynthesizer does its work.
*/
#import <AVFoundation/AVFoundation.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <iterator>
#include <mutex>
#include <thread>
#include <tuple>

#include "SpeechEngines.h"

using namespace std;

// What a piece of speech has given so far. (Buffers may still come after it was given up.)
@interface AmpSpeechJob : NSObject<AVSpeechSynthesizerDelegate> {
@public
    std::mutex lock;
    std::vector<int16_t> pcm;
    unsigned rate;
    bool ended, tooMuch;
    std::chrono::steady_clock::time_point last;
}
- (void)add:(AVAudioBuffer*)buffer;
@end

@implementation AmpSpeechJob

- (void)add:(AVAudioBuffer*)buffer {
    if (![buffer isKindOfClass:[AVAudioPCMBuffer class]])
        return;
    AVAudioPCMBuffer* b = (AVAudioPCMBuffer*)buffer;
    lock_guard<mutex> g(lock);
    // (documented as the end, but not every version of macOS sends it)
    if (b.frameLength == 0) {
        ended = true;
        return;
    }
    if (ended || tooMuch)
        return;
    rate = (unsigned)lround(b.format.sampleRate);
    last = chrono::steady_clock::now();
    const unsigned n = b.frameLength, step = (unsigned)b.stride;
    // (a minute)
    if (pcm.size() + n > (size_t)rate * 60) {
        tooMuch = true;
        return;
    }
    if (b.floatChannelData)
        for (unsigned i = 0; i < n; i++)
            pcm.push_back((int16_t)lrintf(clamp(b.floatChannelData[0][i * step], -1.0f, 1.0f) * 32767.0f));
    else if (b.int16ChannelData)
        for (unsigned i = 0; i < n; i++)
            pcm.push_back(b.int16ChannelData[0][i * step]);
}

- (void)end {
    lock_guard<mutex> g(lock);
    ended = true;
}

- (void)speechSynthesizer:(AVSpeechSynthesizer*)s didFinishSpeechUtterance:(AVSpeechUtterance*)u {
    [self end];
}

- (void)speechSynthesizer:(AVSpeechSynthesizer*)s didCancelSpeechUtterance:(AVSpeechUtterance*)u {
    [self end];
}

@end

namespace kc1fsz {
    namespace amp {

// The longest that a piece of speech may take to make
static const auto TIMEOUT = chrono::seconds(15);
// Without any word of the end, nothing new for this long is taken for it
static const auto QUIET = chrono::milliseconds(1500);

/**
 * AVSpeechUtterance's rate goes from 0 to 1 and isn't words a minute: this is how fast a voice
 * is at 0, 0.1 ... 1, where 1 is its normal speed (0.5). Measured with Samantha.
 */
static const float SPEEDS[] = { 0.55, 0.67, 0.72, 0.83, 0.91, 1.0, 1.59, 2.11, 2.80, 3.51, 4.03 };

static float utteranceRate(float speed) {
    const int n = size(SPEEDS);
    if (speed <= SPEEDS[0])
        return 0;
    for (int i = 1; i < n; i++)
        if (speed <= SPEEDS[i])
            return (i - 1 + (speed - SPEEDS[i - 1]) / (SPEEDS[i] - SPEEDS[i - 1])) / (n - 1);
    return 1;
}

static string str(NSString* s) {
    return s ? string(s.UTF8String) : string();
}

vector<SpeechEngine> engineList() {
    // (there can be hundreds of them, and this is asked for with every change of the settings)
    static mutex one;
    static vector<SpeechEngine> known;
    static chrono::steady_clock::time_point knownAt;
    lock_guard<mutex> g(one);
    const auto now = chrono::steady_clock::now();
    if (!known.empty() && now - knownAt < chrono::seconds(30))
        return known;

    @autoreleasepool {
        SpeechEngine e;
        e.id = "mac";
        e.name = "Mac voices";
        e.accents = { { "", "The voice's own" } };
        e.voices = { { "", "The Mac's default voice" } };
        // The ones of the Mac's own language are first, and the novelty ones last
        struct V { int order; string language, name, id; };
        vector<V> all;
        NSString* mine = [AVSpeechSynthesisVoice currentLanguageCode];
        NSString* family = [mine componentsSeparatedByString:@"-"].firstObject;
        for (AVSpeechSynthesisVoice* v in [AVSpeechSynthesisVoice speechVoices]) {
            bool novelty = false;
            if (@available(macOS 14.0, *)) {
                // (a Personal Voice needs a permission of its own)
                if (v.voiceTraits & AVSpeechSynthesisVoiceTraitIsPersonalVoice)
                    continue;
                novelty = v.voiceTraits & AVSpeechSynthesisVoiceTraitIsNoveltyVoice;
            }
            NSString* language = [[NSLocale currentLocale] localizedStringForLocaleIdentifier:v.language];
            const string l = str(language ? language : v.language);
            string name = str(v.name) + ", " + l;
            if (v.quality == AVSpeechSynthesisVoiceQualityEnhanced)
                name += ", enhanced";
            else if (v.quality == AVSpeechSynthesisVoiceQualityPremium)
                name += ", premium";
            all.push_back({ novelty ? 3 : [v.language isEqualToString:mine] ? 0 : 
                [v.language hasPrefix:family] ? 1 : 2, l, name, str(v.identifier) });
        }
        sort(all.begin(), all.end(), [](const V& a, const V& b) {
            return tie(a.order, a.language, a.name) < tie(b.order, b.language, b.name);
        });
        for (const V& v : all)
            e.voices.push_back({ v.id, v.name });
        known = { e };
        knownAt = now;
        return known;
    }
}

bool engineAvailable(const string& engine) {
    return engine == "mac";
}

bool engineSpeak(const SpeechService::Settings& s, const string& say, vector<int16_t>& pcm, 
    unsigned& rate, string& err) {

    // (one at a time)
    static mutex one;
    lock_guard<mutex> g(one);

    @autoreleasepool {
        AVSpeechSynthesisVoice* voice = nil;
        if (!s.voice.empty()) {
            voice = [AVSpeechSynthesisVoice voiceWithIdentifier:@(s.voice.c_str())];
            if (!voice) {
                err = "doesn't have that voice any more";
                return false;
            }
        }
        // The English voices say the name of the letter A for "eh" in a call sign; an "A" is 
        // the one in "a dog" for some of them
        NSString* language = voice ? voice.language : [AVSpeechSynthesisVoice currentLanguageCode];
        NSString* text = @(([language hasPrefix:@"en"] ? 
            SpeechService::spellLetters(say, SpeechService::Letters::ESPEAK) : say).c_str());
        if (!text) {
            err = "can't say that";
            return false;
        }
        AVSpeechUtterance* utterance = [AVSpeechUtterance speechUtteranceWithString:text];
        utterance.voice = voice;
        utterance.rate = utteranceRate(s.rate / 180.0);
        // (0.5 to 2: an octave down or up)
        utterance.pitchMultiplier = pow(2.0, (s.pitch - 50) / 50.0);

        AmpSpeechJob* job = [AmpSpeechJob new];
        __block AVSpeechSynthesizer* synth = nil;
        dispatch_async(dispatch_get_main_queue(), ^{
            synth = [AVSpeechSynthesizer new];
            synth.delegate = job;
            [synth writeUtterance:utterance toBufferCallback:^(AVAudioBuffer* buffer) { [job add:buffer]; }];
        });

        const auto start = chrono::steady_clock::now();
        bool ended = false, tooMuch = false;
        while (!ended && !tooMuch && chrono::steady_clock::now() - start < TIMEOUT) {
            this_thread::sleep_for(chrono::milliseconds(5));
            lock_guard<mutex> l(job->lock);
            tooMuch = job->tooMuch;
            ended = job->ended || (!job->pcm.empty() && chrono::steady_clock::now() - job->last > QUIET);
        }
        // (it is let go where it was made)
        dispatch_async(dispatch_get_main_queue(), ^{
            if (!ended)
                [synth stopSpeakingAtBoundary:AVSpeechBoundaryImmediate];
            synth.delegate = nil;
            synth = nil;
        });
        lock_guard<mutex> l(job->lock);
        if (!ended) {
            err = tooMuch ? "said too much" : "took too long";
            return false;
        }
        if (job->pcm.empty()) {
            err = "didn't give any audio";
            return false;
        }
        pcm = std::move(job->pcm);
        rate = job->rate;
        return true;
    }
}

    }
}
