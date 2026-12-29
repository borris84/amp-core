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
#include <chrono>
#include <cstdio>
#include <cstring>

#include "kc1fsz-tools/Log.h"

#include "AudioFile.h"
#include "PlaybackQueue.h"

using namespace std;

namespace kc1fsz {
    namespace amp {

// How far ahead of the audio each lane is read
static const unsigned LOOKAHEAD_FRAMES = 150;
// Frames read at a time
static const unsigned READ_BATCH = 10;

PlaybackQueue::Item::Item() { }
PlaybackQueue::Item::~Item() { }

PlaybackQueue::PlaybackQueue(Log& log)
:   _log(log) {
}

PlaybackQueue::~PlaybackQueue() {
    stop();
}

void PlaybackQueue::start() {
    if (_running)
        return;
    _running = true;
    _thread = thread([this]() { _run(); });
}

void PlaybackQueue::stop() {
    _running = false;
    _cond.notify_all();
    if (_thread.joinable())
        _thread.join();
}

string PlaybackQueue::_seconds(unsigned frames) {
    char b[32];
    snprintf(b, sizeof(b), "%.1f s", frames / 50.0);
    return b;
}

bool PlaybackQueue::add(const vector<Request>& files, string& reply) {

    if (files.empty()) {
        reply = "No files.";
        return false;
    }

    // Open everything first so that a request with a bad name is left out
    // as a whole
    vector<ItemPtr> items;
    for (const auto& f : files) {
        string name = f.name;
        if (!name.empty() && name[0] != '/' && !_dir.empty())
            name = _dir + "/" + name;
        string err;
        const string path = AudioFileReader::resolve(name, err);
        if (path.empty()) {
            reply = err + ". Nothing was queued.";
            return false;
        }
        auto item = make_shared<Item>();
        item->reader = make_unique<AudioFileReader>();
        if (!item->reader->open(path.c_str(), err)) {
            reply = path + ": " + err + ". Nothing was queued.";
            return false;
        }
        item->held = f.held;
        item->name = f.name;
        item->path = path;
        item->description = item->reader->getDescription();
        item->frameCount = item->reader->getFrameCount();
        items.push_back(item);
    }

    {
        lock_guard<mutex> lock(_mutex);
        if (_now.size() + _held.size() + items.size() > MAX_FILES) {
            reply = "The queue is full (" + to_string(MAX_FILES) + " files). Nothing was queued.";
            return false;
        }
        const uint64_t request = _nextRequest++;
        for (auto& item : items) {
            item->request = request;
            (item->held ? _held : _now).push_back(item);
        }
    }
    _cond.notify_all();

    reply.clear();
    for (const auto& item : items) {
        reply += string(item->held ? "Held until the channel is clear: " : "Playing now: ") +
            item->path + " (" + item->description + ", " + _seconds(item->frameCount) + ")\n";
    }
    return true;
}

bool PlaybackQueue::addHeld(const string& name, const vector<int16_t>& pcm48, unsigned maxWaitMs) {
    if (pcm48.empty())
        return false;
    auto item = make_shared<Item>();
    item->held = true;
    item->name = item->path = name;
    item->description = "speech";
    item->waitMs = maxWaitMs;
    item->eof = true;
    for (size_t at = 0; at < pcm48.size(); at += BLOCK_SIZE_48K) {
        vector<int16_t> f(BLOCK_SIZE_48K);
        copy(pcm48.begin() + at, pcm48.begin() + min(pcm48.size(), at + BLOCK_SIZE_48K), f.begin());
        item->frames.push_back(std::move(f));
    }
    item->frameCount = item->frames.size();
    lock_guard<mutex> lock(_mutex);
    if (_now.size() + _held.size() >= MAX_FILES)
        return false;
    item->request = _nextRequest++;
    _held.push_back(item);
    return true;
}

unsigned PlaybackQueue::clear() {
    lock_guard<mutex> lock(_mutex);
    const unsigned n = _now.size() + _held.size();
    _now.clear();
    _held.clear();
    _nowPlaying = false;
    _heldPlaying = false;
    _nowLeadIn = 0;
    _heldLeadIn = 0;
    return n;
}

unsigned PlaybackQueue::size() const {
    lock_guard<mutex> lock(_mutex);
    return _now.size() + _held.size();
}

string PlaybackQueue::status() const {
    lock_guard<mutex> lock(_mutex);
    if (_now.empty() && _held.empty())
        return "Nothing is playing.\n";
    string r;
    for (unsigned i = 0; i < _now.size(); i++) {
        const Item& it = *_now[i];
        r += (i == 0 && _nowPlaying) ?
            "Playing:  " + it.path + " (" + _seconds(it.played) + " of " + _seconds(it.frameCount) + ")\n" :
            "Next:     " + it.path + " (" + _seconds(it.frameCount) + ")\n";
    }
    for (unsigned i = 0; i < _held.size(); i++) {
        const Item& it = *_held[i];
        if (i == 0 && _heldPlaying)
            r += "Playing:  " + it.path + " (" + _seconds(it.played) + " of " + _seconds(it.frameCount) + ")\n";
        else
            r += "Held:     " + it.path + " (" + _seconds(it.frameCount) +
                ", waits for the channel to be clear)\n";
    }
    return r;
}

/**
 * The reader thread: keeps each lane read a few seconds ahead.
 */
void PlaybackQueue::_run() {
    while (_running) {
        ItemPtr target;
        {
            unique_lock<mutex> lock(_mutex);
            for (auto* lane : { &_now, &_held }) {
                // The first file in the lane that isn't all read, if the
                // lane isn't far enough ahead already
                unsigned ahead = 0;
                for (const auto& it : *lane) {
                    if (!it->eof) {
                        if (ahead + it->frames.size() < LOOKAHEAD_FRAMES)
                            target = it;
                        break;
                    }
                    ahead += it->frames.size();
                }
                if (target)
                    break;
            }
            if (!target) {
                _cond.wait_for(lock, chrono::milliseconds(100));
                continue;
            }
        }

        // Read without holding the lock (the disk may be slow)
        vector<vector<int16_t>> got;
        bool end = false;
        for (unsigned i = 0; i < READ_BATCH; i++) {
            vector<int16_t> f(BLOCK_SIZE_48K);
            if (!target->reader->readFrame(f.data())) {
                end = true;
                break;
            }
            got.push_back(std::move(f));
        }

        lock_guard<mutex> lock(_mutex);
        for (auto& f : got)
            target->frames.push_back(std::move(f));
        if (end) {
            target->eof = true;
            target->reader.reset();
        }
    }
}

bool PlaybackQueue::_take(deque<ItemPtr>& lane, int16_t* out) {
    Item& it = *lane.front();
    if (!it.announced) {
        it.announced = true;
        _log.info("Playback: %s (%s, %s)", it.path.c_str(), it.description.c_str(),
            _seconds(it.frameCount).c_str());
    }
    if (it.frames.empty()) {
        if (!it.eof) {
            // Not read yet. Stay keyed.
            memset(out, 0, BLOCK_SIZE_48K * sizeof(int16_t));
            return true;
        }
    } else {
        memcpy(out, it.frames.front().data(), BLOCK_SIZE_48K * sizeof(int16_t));
        it.frames.pop_front();
        it.played++;
        // Let the reader know there's room
        if (it.played % 25 == 0)
            _cond.notify_all();
    }
    if (it.frames.empty() && it.eof) {
        lane.pop_front();
        _cond.notify_all();
    }
    return true;
}

bool PlaybackQueue::tick(bool busy, int16_t* out) {

    unique_lock<mutex> lock(_mutex, try_to_lock);
    // Somebody else (a command) has the lock: hold on to the timing state
    // rather than wait in the audio thread. This is rare and costs one frame.
    if (!lock.owns_lock())
        lock.lock();

    if (busy)
        _quietMs = 0;
    else if (_quietMs < 3600000)
        _quietMs += 20;

    int16_t nowFrame[BLOCK_SIZE_48K];
    int16_t heldFrame[BLOCK_SIZE_48K];
    bool haveNow = false, haveHeld = false;

    // Immediate files
    if (!_now.empty()) {
        if (!_nowPlaying) {
            _nowPlaying = true;
            _nowLeadIn = _playedLastTick ? 0 : _leadInFrames;
        }
        if (_nowLeadIn > 0) {
            _nowLeadIn--;
            memset(nowFrame, 0, sizeof(nowFrame));
            haveNow = true;
        } else {
            haveNow = _take(_now, nowFrame);
        }
        if (_now.empty())
            _nowPlaying = false;
    } else {
        _nowPlaying = false;
    }

    // Those that have waited too long (not the one that is playing)
    for (auto i = _held.begin(); i != _held.end(); ) {
        Item& it = **i;
        if (it.waitMs == 0 || (_heldPlaying && it.request == _heldRequest))
            ++i;
        else if (it.waitMs > 20) {
            it.waitMs -= 20;
            ++i;
        } else {
            _log.info("Playback: %s left out, the channel wasn't clear", it.path.c_str());
            i = _held.erase(i);
        }
    }

    // Held files
    if (!_held.empty() && !_heldPlaying) {
        const ItemPtr& h = _held.front();
        // The immediate part of the same request goes first
        bool ownWaiting = false;
        for (const auto& n : _now)
            if (n->request == h->request)
                ownWaiting = true;
        if (!haveNow && !_nowPlaying && !ownWaiting && _quietMs >= _idleMs) {
            _heldPlaying = true;
            _heldRequest = h->request;
            _heldLeadIn = _playedLastTick ? 0 : _leadInFrames;
        }
    }
    if (_heldPlaying) {
        if (_heldLeadIn > 0) {
            _heldLeadIn--;
            memset(heldFrame, 0, sizeof(heldFrame));
            haveHeld = true;
        } else if (!_held.empty()) {
            haveHeld = _take(_held, heldFrame);
        }
        // The string ends when the next file belongs to another request
        // (which waits for the channel to be clear on its own)
        if (_held.empty() || _held.front()->request != _heldRequest)
            _heldPlaying = false;
    }

    if (haveNow && haveHeld) {
        for (unsigned i = 0; i < BLOCK_SIZE_48K; i++)
            out[i] = (int16_t)((nowFrame[i] >> 1) + (heldFrame[i] >> 1));
    } else if (haveNow) {
        memcpy(out, nowFrame, sizeof(nowFrame));
    } else if (haveHeld) {
        memcpy(out, heldFrame, sizeof(heldFrame));
    }
    _playedLastTick = haveNow || haveHeld;
    return _playedLastTick;
}

    }
}
