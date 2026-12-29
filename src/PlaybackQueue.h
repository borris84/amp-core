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
#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "amp/Ampersand.h"

namespace kc1fsz {

class Log;

    namespace amp {

class AudioFileReader;

/**
 * Sound files played to everyone in the conference, like app_rpt's
 * "rpt playback". Each request is a string of files that play one right
 * after another. A file is either:
 *
 * - Immediate: it plays now, whatever else is going on (after the immediate
 *   files of earlier requests).
 * - Held: it waits until nobody is transmitting (and the immediate files of
 *   its own request have played), then plays. Once a request's held files
 *   start they all play back to back.
 *
 * Before a string starts from silence there is a lead-in: silence that is sent
 * so that the radios on the far end key up and open their tone squelch before
 * the first word.
 *
 * The files are read and resampled to 48K by a thread of our own, a few
 * seconds ahead, so long files are fine and the next file is ready the
 * moment the one before it ends. The audio thread calls tick().
 */
class PlaybackQueue {
public:

    struct Request {
        std::string name;
        bool held = false;
    };

    PlaybackQueue(Log& log);
    ~PlaybackQueue();

    void start();
    void stop();

    /** Where names that don't start with / are looked for. */
    void setDirectory(const std::string& dir) { _dir = dir; }
    /** Silence that is sent before a string starts from silence. */
    void setLeadInMs(unsigned ms) { _leadInFrames = (ms + 19) / 20; }
    /** How long nobody must transmit before held files start. */
    void setIdleMs(unsigned ms) { _idleMs = ms; }

    unsigned getLeadInMs() const { return _leadInFrames * 20; }
    unsigned getIdleMs() const { return _idleMs; }

    /**
     * Opens the files of a request and queues them. If any of them can't be
     * played then nothing is queued. A name without an extension is looked
     * for the way Asterisk does (see AudioFileReader::resolve()).
     *
     * (Any thread)
     * @param reply What was queued, or what the problem was.
     */
    bool add(const std::vector<Request>& files, std::string& reply);

    /**
     * Queues sound that is made already (ex: speech), as a held file. (Any thread)
     * @param pcm48 48K, mono
     * @param maxWaitMs It is left out if the channel hasn't been clear for this long
     */
    bool addHeld(const std::string& name, const std::vector<int16_t>& pcm48, unsigned maxWaitMs);

    /**
     * Stops what is playing and empties the queue. (Any thread)
     * @returns How many files were taken away.
     */
    unsigned clear();

    /** What is playing and waiting. (Any thread) */
    std::string status() const;

    /** Files playing or waiting. (Any thread) */
    unsigned size() const;

    /**
     * Called by the audio thread every 20ms.
     * @param busy Somebody is transmitting (held files wait).
     * @param out Filled with this tick's audio when there is some.
     * @returns True if there is playback audio this tick (the lead-in
     *   counts: it is silence that keys the far end).
     */
    bool tick(bool busy, int16_t* out);

    static const unsigned MAX_FILES = 64;

private:

    struct Item {
        uint64_t request = 0;
        bool held = false;
        std::string name;
        std::string path;
        std::string description;
        unsigned frameCount = 0;
        // Only the reader thread touches the reader
        std::unique_ptr<AudioFileReader> reader;
        // Guarded by _mutex
        std::deque<std::vector<int16_t>> frames;
        bool eof = false;
        unsigned played = 0;
        bool announced = false;
        // How much longer it waits for the channel (0: as long as it takes)
        unsigned waitMs = 0;
        Item();
        ~Item();
    };
    using ItemPtr = std::shared_ptr<Item>;

    void _run();
    bool _take(std::deque<ItemPtr>& lane, int16_t* out);
    static std::string _seconds(unsigned frames);

    Log& _log;
    std::string _dir;
    unsigned _leadInFrames = 25;
    unsigned _idleMs = 500;

    mutable std::mutex _mutex;
    std::condition_variable _cond;
    std::deque<ItemPtr> _now;
    std::deque<ItemPtr> _held;
    uint64_t _nextRequest = 1;

    // Audio thread state (guarded by _mutex too)
    bool _nowPlaying = false;
    unsigned _nowLeadIn = 0;
    bool _heldPlaying = false;
    uint64_t _heldRequest = 0;
    unsigned _heldLeadIn = 0;
    unsigned _quietMs = 0;
    bool _playedLastTick = false;

    std::atomic<bool> _running { false };
    std::thread _thread;
};

    }
}
