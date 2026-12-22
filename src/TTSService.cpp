/**
 * Copyright (C) 2025, Bruce MacKinnon KC1FSZ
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
#include <iostream>
#include <cstring> 
#include <fstream>
#include <thread>
#include <chrono>
#include <algorithm>
#include <cmath>

#include <piper.h>

#include <vector>
#include <stdexcept>
#include <set>
#include <string>

#include "ElevenLabsTTS.h"
#include "SpeechCache.h"
#include "SpeechPieces.h"
#include "TTSCancel.h"
#include "Loudness.h"

#include "kc1fsz-tools/Log.h"
#include "kc1fsz-tools/Clock.h"
#include "kc1fsz-tools/threadsafequeue2.h"

#include "Message.h"
#include "ThreadUtil.h"
#include "Transcoder_SLIN_48K.h"
#include "amp/Resampler.h"

using namespace std;

namespace kc1fsz {

    namespace amp {

static void queueComfortNoise(const Message& req, unsigned ms,
    threadsafequeue2<MessageCarrier>* ttsQueueRes) {    

    float omega = 10.0f * 2.0f * 3.1415926f / 48000.0f;
    float phi = 0;
    float amp = 0.01;
    //Transcoder_SLIN_48K trans;

    for (unsigned i = 0; i < ms / 20; i++) {

        int16_t pcm48k[BLOCK_SIZE_48K];

        // For now we are using a low tone
        for (unsigned j = 0; j < BLOCK_SIZE_48K; j++) {
            pcm48k[j] = amp * 32767.0f * std::cos(phi);
            phi += omega;
        }

        /*
        // Transcode to SLIN 48K
        // #### TODO: CHANGE TO PCM 48K
        uint8_t slin48k[BLOCK_SIZE_48K * sizeof(int16_t)];
        trans.encode(pcm48k, BLOCK_SIZE_48K, 
            slin48k, BLOCK_SIZE_48K * sizeof(int16_t));
        */
        // Queue a message
        MessageCarrier res(Message::Type::TTS_AUDIO, CODECType::IAX2_CODEC_PCM_48K,  
            BLOCK_SIZE_48K * sizeof(int16_t), (const uint8_t*)pcm48k, 0, 0);
        res.setSource(req.getDestBusId(), req.getDestCallId());
        res.setDest(req.getSourceBusId(), req.getSourceCallId());
        ttsQueueRes->push(res);
    }
}

// #### TODO: CAN CONSOLIDATE WITH SOME OF THE CODE ABOVE

// A utility function that does some repetitive things:
// 1. Resamples the PCM to 48K
// 2. Transcodes to SLIN 48K
// 3. Makes a Message
// 4. Publishes the Message
static void upsampleAndPublsh(const Message& req, 
    int16_t* pcmLow, unsigned pcmLowSize,
    Transcoder_SLIN_48K& trans,
    Resampler& resampler, 
    threadsafequeue2<MessageCarrier>* ttsQueueRes) {

    // Resample
    int16_t pcm48k[BLOCK_SIZE_48K];
    resampler.resample(pcmLow, pcmLowSize, pcm48k, BLOCK_SIZE_48K);
    /*
    // Transcode to SLIN 48K
    // #### TODO: CHANGE TO PCM 48K
    uint8_t slin48k[BLOCK_SIZE_48K * sizeof(int16_t)];
    trans.encode(pcm48k, BLOCK_SIZE_48K, 
        slin48k, BLOCK_SIZE_48K * sizeof(int16_t));
    */
    // Queue a message
    MessageCarrier res(Message::Type::TTS_AUDIO, CODECType::IAX2_CODEC_PCM_48K, 
        BLOCK_SIZE_48K * sizeof(int16_t), (const uint8_t*)pcm48k, 
        0, 0);
    res.setSource(req.getDestBusId(), req.getDestCallId());
    res.setDest(req.getSourceBusId(), req.getSourceCallId());
    ttsQueueRes->push(res);
}

static int queueAudioFile(const Message& req, const char* fileName, 
    threadsafequeue2<MessageCarrier>* ttsQueueRes) {    
    
    string fullPath(fileName);
    unsigned rate, blockSize;

    if (fullPath.ends_with(".sln")) {
        rate = 8000;
        blockSize = BLOCK_SIZE_8K;
    } 
    else if (fullPath.ends_with(".s16")) {
        rate = 16000;
        blockSize = BLOCK_SIZE_16K;
    } 
    else if (fullPath.ends_with(".s48")) {
        rate = 48000;
        blockSize = BLOCK_SIZE_48K;
    } 
    else return -2;

    ifstream aud(fullPath, std::ios::binary);
    if (!aud.is_open())
        return -1;

    // Make space for 48K at most
    int16_t pcmLow[BLOCK_SIZE_48K];
    unsigned pcmPtr = 0;

    // Mono 16-bit
    char buffer[2];
    amp::Resampler resampler;
    resampler.setRates(rate, 48000);
    Transcoder_SLIN_48K trans;

    // We are reading 2 bytes at a time: 2 bytes per LE PCM sample
    while (aud.read(buffer, 2)) {
        pcmLow[pcmPtr++] = unpack_int16_le((const uint8_t*)buffer);
        if (pcmPtr == blockSize) {
            upsampleAndPublsh(req, pcmLow, blockSize, trans, resampler, ttsQueueRes);
            pcmPtr = 0;
        }
    }

    // Clean up last frame with silence
    if (pcmPtr < blockSize) {
        for (unsigned i = 0; i < blockSize - pcmPtr; i++)
            pcmLow[pcmPtr++] = 0;
        upsampleAndPublsh(req, pcmLow, blockSize, trans, resampler, ttsQueueRes);
    }

    return 0;
}

static void queueTTSEnd(const Message& req, threadsafequeue2<MessageCarrier>* ttsQueueRes) {
    // Send a TTS_END signal so the call will know that this TTS process is finished.
    MessageEmpty res(Message::Type::TTS_END, 0, 0, 0);
    // Swap source/dest
    res.setSource(req.getDestBusId(), req.getDestCallId());
    res.setDest(req.getSourceBusId(), req.getSourceCallId());
    ttsQueueRes->push(res);
}

// ------ Text To Speech Thread ----------------------------------------------

void ttsLoop(Log* loga, threadsafequeue2<MessageCarrier>* ttsQueueReq,
    threadsafequeue2<MessageCarrier>* ttsQueueRes, std::atomic<bool>* runFlag) {

    Log& log = *loga;

    setThreadName("TTS");
    lowerThreadPriority();

    log.info("Start TTS thread");

    // Where the speech comes from: Piper (here), or ElevenLabs (AMP_TTS_ENGINE=
    // ELEVENLABS), with Piper when ElevenLabs can't be reached
    auto env = [](const char* n, const char* d) { 
        const char* v = getenv(n); return std::string(v && v[0] ? v : d); };
    ElevenLabsTTS::Config ec = ElevenLabsTTS::configFromEnv();
    // How fast the voice speaks: 0.7 to 1.2 (ElevenLabs' range), 1.0 normal
    const std::string speedSetting = env("AMP_ELEVENLABS_SPEED", "");
    if (!speedSetting.empty()) {
        const double sp = atof(speedSetting.c_str());
        if (sp >= 0.7 && sp <= 1.2)
            ec.speed = sp;
        else
            log.error("AMP_ELEVENLABS_SPEED=%s isn't from 0.7 to 1.2: the voice's own speed is used", 
                speedSetting.c_str());
    }
    ElevenLabsTTS eleven(ec);
    const bool useEleven = env("AMP_TTS_ENGINE", "PIPER") == "ELEVENLABS";
    if (useEleven && !eleven.configured())
        log.error("AMP_TTS_ENGINE=ELEVENLABS needs AMP_ELEVENLABS_API_KEY and AMP_ELEVENLABS_VOICE_ID: Piper is used");
    else if (useEleven)
        log.info("Speech from ElevenLabs (%s, voice %s%s), Piper if that fails", ec.model.c_str(), 
            ec.voiceId.c_str(), ec.speed > 0 ? (", speed " + speedSetting).c_str() : "");
    // ElevenLabs' speech is kept on disk (AMP_TTS_CACHE_DIR, by default the
    // service's cache folder from systemd: $CACHE_DIRECTORY; OFF: only in memory),
    // up to AMP_TTS_CACHE_MB (1024), so that it's paid for once, also across restarts
    SpeechCache disk;
    if (useEleven && eleven.configured()) {
        const char* sd = getenv("CACHE_DIRECTORY");
        // (systemd may give several folders, separated by ':': the first)
        std::string sysDir = sd ? sd : "";
        if (sysDir.find(':') != std::string::npos)
            sysDir = sysDir.substr(0, sysDir.find(':'));
        const std::string dir = env("AMP_TTS_CACHE_DIR", sysDir.c_str());
        const long mb = atol(env("AMP_TTS_CACHE_MB", "1024").c_str());
        if (dir.empty() || dir == "OFF")
            log.info("Speech is kept in memory only (the last 64): AMP_TTS_CACHE_DIR keeps it on disk");
        else if (mb <= 0)
            log.error("AMP_TTS_CACHE_MB must be more than 0: speech is kept in memory only");
        else {
            std::string err;
            if (disk.open(dir, (uint64_t)mb * 1024 * 1024, err)) {
                eleven.setDiskCache(&disk);
                log.info("Speech is kept in %s: %u pieces, %.1f MB of at most %ld MB", dir.c_str(),
                    disk.count(), disk.bytes() / 1048576.0, mb);
            } else
                log.error("Speech can't be kept on disk (%s): only in memory", err.c_str());
        }
    }
    // ElevenLabs is asked for a sentence or clause at a time and the pieces are
    // joined (AMP_TTS_PIECES: CLAUSES, SENTENCES, or OFF: the whole text at once)
    const std::string piecesSetting = env("AMP_TTS_PIECES", "CLAUSES");
    const bool pieces = piecesSetting != "OFF";
    const bool clauses = piecesSetting != "SENTENCES" && pieces;
    if (useEleven && eleven.configured())
        log.info("Speech is asked for %s", !pieces ? "whole" : clauses ? "a sentence or clause at a time" :
            "a sentence at a time");
    // The quiet put between the pieces: after a sentence, after a comma
    const unsigned SENTENCE_GAP_MS = 300, CLAUSE_GAP_MS = 150;
    std::set<std::string> diskErrorsLogged;

    // Speech is brought to this loudness (AMP_TTS_LUFS, OFF: as it comes)
    const std::string lufsSetting = env("AMP_TTS_LUFS", "-23");
    const bool normalize = lufsSetting != "OFF";
    const double targetLufs = normalize ? atof(lufsSetting.c_str()) : 0;
    if (normalize)
        log.info("Speech is brought to %.1f LUFS", targetLufs);
    // The quiet that the speech engines put before and after what they say is
    // cut off (AMP_TTS_TRIM=OFF keeps it), so that what follows the speech (ex:
    // the parrot's playback) comes right after it. The pre/post silence that a
    // request asks for is still added.
    const bool trim = env("AMP_TTS_TRIM", "ON") != "OFF";

    char path0[128];
    snprintf(path0, 128, "%s/en_US-amy-low.onnx", getenv("AMP_PIPER_DIR"));
    char path1[128];
    snprintf(path1, 128, "%s/en_US-amy-low.onnx.json", getenv("AMP_PIPER_DIR"));
    char path2[128];
    snprintf(path2, 128, "%s/espeak-ng-data", getenv("AMP_PIPER_DIR"));

    piper_synthesizer *synth = piper_create(path0, path1, path2);
    if (synth == 0) {
        log.error("Failed to initialize piper TTS");
        if (!(useEleven && eleven.configured()))
            return;
    }

    // Change options here:
    // options.length_scale = 2;
    // options.speaker_id = 5;
    piper_synthesize_options options;
    if (synth)
        options = piper_default_synthesize_options(synth);

    // Used for converting TTS audio to 48k
    amp::Resampler ttsResampler;
    ttsResampler.setRates(16000, 48000);

    // Piper's speech (16K), as 48K
    auto piperSpeech = [&](const char* text, std::vector<int16_t>& pcm48) {
        pcm48.clear();
        if (!synth)
            return false;
        ttsResampler.reset();
        piper_synthesize_start(synth, text, &options);
        int16_t pcm16[BLOCK_SIZE_16K];
        unsigned ptr = 0;
        auto flush = [&]() {
            int16_t out[BLOCK_SIZE_48K];
            ttsResampler.resample(pcm16, BLOCK_SIZE_16K, out, BLOCK_SIZE_48K);
            pcm48.insert(pcm48.end(), out, out + BLOCK_SIZE_48K);
        };
        piper_audio_chunk chunk;
        while (piper_synthesize_next(synth, &chunk) != PIPER_DONE) {
            for (unsigned i = 0; i < chunk.num_samples; i++) {
                // Samples are in native float32 format
                const float v = std::max(-1.0f, std::min(1.0f, chunk.samples[i]));
                pcm16[ptr++] = (int16_t)(32767.0f * v);
                if (ptr == BLOCK_SIZE_16K) {
                    flush();
                    ptr = 0;
                }
            }
        }
        if (ptr > 0) {
            for (unsigned i = ptr; i < BLOCK_SIZE_16K; i++)
                pcm16[i] = 0;
            flush();
        }
        return true;
    };

    // Processing loop
    while (runFlag->load()) {

        // Attempt to take a TTS request off the request queue. Use a long
        // timeout to avoid high CPU
        MessageCarrier req;
        if (ttsQueueReq->try_pop(req, 500)) {
            // A call that has ended doesn't need what it asked for
            if (TTSCancel::isCancelled(req.getSourceCallId())) {
                if (req.getType() == Message::Type::TTS_REQ && req.size() == sizeof(PayloadTTS))
                    log.info("TTS request dropped (the call has ended): \"%s\"", 
                        ((const PayloadTTS*)req.body())->req);
                continue;
            }
            // (anything that goes wrong with one request, ex: text that isn't UTF-8,
            // ends that request, not the program: the call is told it's done)
            try {
            if (req.getType() == Message::Type::TTS_REQ) {

                assert(req.size() == sizeof(PayloadTTS));
                const PayloadTTS* payload = (PayloadTTS*)req.body();

                // (another language, and the tag: ex "fr [Quebec French accent]")
                const std::string language = payload->language;
                const std::string tag = payload->tag;
                const std::string fallback = payload->fallback;
                if (language.empty() && tag.empty())
                    log.info("TTS request: \"%s\"", payload->req);
                else
                    log.info("TTS request (%s%s%s): \"%s\"", language.empty() ? "en" : language.c_str(),
                        tag.empty() ? "" : " ", tag.c_str(), payload->req);

                // The whole of the speech first (it is measured to set its loudness)
                std::vector<int16_t> pcm48;
                const char* from = "Piper";
                std::string fromStore;
                bool ok = false;
                if (useEleven && eleven.configured()) {
                    std::string err;
                    bool cached = false;
                    const bool codeOk = eleven.languageCodeAccepted();
                    std::vector<SpeechPiece> parts;
                    if (pieces)
                        splitSpeech(payload->req, clauses, parts);
                    std::string fromText;
                    if (parts.size() <= 1) {
                        ok = eleven.synthesize(payload->req, language, tag, pcm48, cached, err);
                        fromText = cached ? "ElevenLabs (said before)" : "ElevenLabs";
                    } else {
                        // Each piece with its silence cut off, and a set pause between them
                        unsigned saidBefore = 0;
                        ok = true;
                        pcm48.clear();
                        for (const SpeechPiece& part : parts) {
                            std::vector<int16_t> one;
                            bool c = false;
                            if (!eleven.synthesize(part.text, language, tag, one, c, err)) {
                                ok = false;
                                break;
                            }
                            if (c)
                                saidBefore++;
                            Loudness::trimSilence48k(one, -55.0, 10, 40);
                            pcm48.insert(pcm48.end(), one.begin(), one.end());
                            const unsigned gap = part.end == SpeechPiece::SENTENCE ? SENTENCE_GAP_MS :
                                part.end == SpeechPiece::CLAUSE ? CLAUSE_GAP_MS : 0;
                            pcm48.insert(pcm48.end(), (size_t)gap * 48, (int16_t)0);
                        }
                        const unsigned n = parts.size();
                        if (saidBefore == n)
                            fromText = "ElevenLabs (said before, " + std::to_string(n) + " pieces)";
                        else if (saidBefore > 0)
                            fromText = "ElevenLabs (" + std::to_string(n) + " pieces, " + 
                                std::to_string(saidBefore) + " said before)";
                        else
                            fromText = "ElevenLabs (" + std::to_string(n) + " pieces)";
                    }
                    const std::string diskErr = eleven.takeDiskError();
                    if (!diskErr.empty() && diskErrorsLogged.insert(diskErr).second)
                        log.error("Speech couldn't be kept on disk: %s", diskErr.c_str());
                    if (codeOk && !eleven.languageCodeAccepted())
                        log.info("ElevenLabs: %s doesn't take a language_code: the text goes without it", 
                            ec.model.c_str());
                    if (ok) {
                        fromStore = fromText;
                        from = fromStore.c_str();
                    } else
                        log.error("ElevenLabs: %s (Piper is used)", err.c_str());
                }
                if (!ok) {
                    // Piper speaks English: what to say in English instead, for 
                    // another language (and nothing if there isn't any)
                    if (language.empty() || language == "en")
                        ok = piperSpeech(payload->req, pcm48);
                    else if (!fallback.empty()) {
                        log.info("TTS in English instead: \"%s\"", fallback.c_str());
                        ok = piperSpeech(fallback.c_str(), pcm48);
                    } else
                        log.info("TTS: nothing to say in English instead");
                }

                if (ok && normalize) {
                    double before = 0, after = 0;
                    // (peaks kept under -1 dBFS)
                    const double gain = Loudness::normalize48k(pcm48, targetLufs, -1.0, &before, &after);
                    log.info("TTS from %s: %.1f LUFS, %+.1f dB to %.1f LUFS", from, before, gain, after);
                } else if (ok)
                    log.info("TTS from %s", from);
                if (ok && trim) {
                    unsigned leadMs = 0, tailMs = 0;
                    Loudness::trimSilence48k(pcm48, -55.0, 10, 40, &leadMs, &tailMs);
                    log.info("TTS silence trimmed: %u ms before, %u ms after", leadMs, tailMs);
                }

                // Some pre-noise 
                queueComfortNoise(req, payload->preSilenceMs, ttsQueueRes);

                // 20 ms at a time (the last one filled out with silence)
                for (size_t i = 0; i < pcm48.size(); i += BLOCK_SIZE_48K) {
                    int16_t frame[BLOCK_SIZE_48K] = { 0 };
                    const size_t n = std::min((size_t)BLOCK_SIZE_48K, pcm48.size() - i);
                    std::copy(pcm48.begin() + i, pcm48.begin() + i + n, frame);
                    MessageCarrier res(Message::Type::TTS_AUDIO, CODECType::IAX2_CODEC_PCM_48K, 
                        BLOCK_SIZE_48K * sizeof(int16_t), (const uint8_t*)frame, 0, 0);
                    res.setSource(req.getDestBusId(), req.getDestCallId());
                    res.setDest(req.getSourceBusId(), req.getSourceCallId());
                    ttsQueueRes->push(res);
                }

                // Some post-noise 
                queueComfortNoise(req, payload->postSilenceMs, ttsQueueRes);

                // Send a TTS_END signal so the call will know that this TTS process is finished.
                queueTTSEnd(req, ttsQueueRes);

                log.info("TTS complete");
            }
            else if (req.getType() == Message::Type::TTS_FILE_REQ) {

                assert(req.size() == sizeof(PayloadTTS));
                const PayloadTTS* payload = (PayloadTTS*)req.body();

                log.info("TTS file request: %s", payload->req);

                // Some pre-noise to allow everyone to key up
                queueComfortNoise(req, payload->preSilenceMs, ttsQueueRes);
                // Queue the actual audio file
                queueAudioFile(req, payload->req, ttsQueueRes);
                // Some post-noise 
                queueComfortNoise(req, payload->postSilenceMs, ttsQueueRes);
                // Send a TTS_END signal so the call will know that this TTS process is finished.
                queueTTSEnd(req, ttsQueueRes);

                log.info("TTS complete");
            }
            } catch (const std::exception& ex) {
                log.error("TTS request failed: %s", ex.what());
                queueTTSEnd(req, ttsQueueRes);
            }
        }
    }

    if (synth)
        piper_free(synth);

    log.info("End TTS thread");
}


    }
}