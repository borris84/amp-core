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
#include <ctime>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "BridgeTap.h"
#include "StreamMixer.h"

namespace kc1fsz {

class Log;

    namespace amp {

/**
 * Records what is heard on a node (everybody in its main channel, mixed, and
 * the node's playback) to WAV files, like app_rpt's archivedir.
 *
 * - TRANSMISSION: a file for each transmission. One starts when anybody is
 *   heard (keyed, or above -50 dBFS) and ends after hangMs of quiet (300 ms of
 *   the quiet is kept at the end).
 * - CONTINUOUS: everything that is heard goes into one file, without the
 *   quiet between transmissions (gapMs of it is kept, plus the same 300 ms
 *   tail). A file ends at midnight (or the hour), or after idleSec with
 *   nothing heard.
 *
 * The audio is kept at 48 kHz while a file is being made (in a hidden .part
 * file) and when it ends it is written at the highest CODEC rate of the
 * callers that were heard in it (8 kHz if they were all ulaw, 16 kHz with a
 * G.722 or SLIN16 caller, 48 kHz with Opus or SLIN48 or the node's
 * playback), or at 8 kHz for RATE_8K. STEREO places each caller as the
 * Icecast stream does (setPositions for fixed places).
 *
 * The audio thread only hands frames over; a thread of our own does the file
 * work, and keeps the folder within maxBytes and maxDays (oldest first).
 *
 * Files are named YYYY-MM-DD-HH-MM-SS-<who>.wav (local time, when it started):
 * who is the first caller heard (TRANSMISSION) or the node (CONTINUOUS).
 */
class NodeArchive : public BridgeTap {
public:

    enum class Policy { OFF, ON, NEVER };
    enum class Mode { TRANSMISSION, CONTINUOUS };
    enum class Format { NATIVE, STEREO, RATE_8K };

    struct Config {
        std::string node;
        std::string dir;
        // ON: recording from the start; OFF: not until it is turned on; NEVER:
        // can't be turned on
        Policy policy = Policy::OFF;
        Mode mode = Mode::TRANSMISSION;
        Format format = Format::NATIVE;
        unsigned hangMs = 2000;
        unsigned gapMs = 0;
        bool hourly = false;
        unsigned idleSec = 600;
        uint64_t maxBytes = 5000ULL * 1000 * 1000;
        unsigned maxDays = 30;
        // The longest a file can be before another is started
        unsigned maxFileSec = 1800;
    };

    struct FileInfo {
        std::string name;
        uint64_t bytes = 0;
        time_t mtime = 0;
        double seconds = 0;
        unsigned rate = 0;
        unsigned channels = 0;
    };

    NodeArchive(Log& log);
    ~NodeArchive();

    /**
     * Reads AMP_NODE<n>_ARCHIVE... style settings with get (the name without
     * the AMP_NODE<n>_ part, ex: "ARCHIVE_MODE"; empty if not set).
     * @returns False (with err) for a setting that isn't right.
     */
    static bool configFrom(const std::function<std::string(const std::string&)>& get,
        const std::string& node, Config& cfg, std::string& err);

    /** Makes the folder and starts. @returns False (with err) if it can't. */
    bool start(const Config& cfg, std::string& err);

    /** Finishes the file being made, and stops (call when the audio has stopped). */
    void stop();

    /** Turns recording on/off. @returns False (with err) for NEVER. */
    bool setEnabled(bool on, std::string& err);
    bool isEnabled() const { return _enabled; }
    bool isRecording() const { return _recording; }
    const Config& config() const { return _cfg; }

    /** Fixed stereo positions (see StreamMixer::setPositions). */
    void setPositions(const std::map<std::string, float>& p) { 
        if (p != _mixer.getPositions()) _mixer.setPositions(p); }

    /** The finished files, newest first (at most max, 0: all). */
    std::vector<FileInfo> list(unsigned max = 0) const;

    /** Deletes a finished file. */
    bool remove(const std::string& name, std::string& err);

    /**
     * Reads part of a finished file (for downloads).
     * @param size The size of the whole file.
     */
    bool read(const std::string& name, uint64_t offset, size_t len, std::string& data,
        uint64_t& size, std::string& err) const;

    /** The "archive ..." commands (NodeCommands extension): the words after "archive". */
    std::string command(const std::vector<std::string>& words, bool canChange);

    /** A short JSON object for amp-central's status: state, recording, files, bytes. */
    std::string statusJson() const;

    /** Whether a name is one of our files (no folders, .wav, not hidden). */
    static bool goodName(const std::string& name);

    /** Reads a WAV header: rate, channels, seconds. */
    static bool wavInfo(const std::string& path, unsigned& rate, unsigned& channels,
        double& seconds);

    // ----- BridgeTap --------------------------------------------------------

    virtual void tapAudio(const BridgeTapSource* sources, unsigned count);

private:

    struct Command {
        enum Kind { OPEN, FRAME, CLOSE } kind = FRAME;
        std::string label;
        time_t time = 0;
        unsigned channels = 1;
        unsigned rate = 0;
        std::vector<int16_t> pcm;
    };

    // ----- The audio thread
    void _post(Command&& c);
    void _open(const std::string& label);
    void _frame(const int16_t* pcm);
    void _close();
    void _flushHeld(unsigned maxFrames);
    unsigned _channels() const { return _cfg.format == Format::STEREO ? 2 : 1; }

    // ----- The writer thread
    void _run();
    void _handle(Command& c);
    void _finish(const std::string& part, const std::string& final, unsigned channels,
        unsigned rate);
    void _recover();
    void _retention();
    void _updateTotals();

    Log& _log;
    Config _cfg;
    StreamMixer _mixer;
    std::atomic<bool> _running { false };
    std::atomic<bool> _enabled { false };
    std::atomic<bool> _recording { false };

    // Audio thread state
    std::vector<int16_t> _mix;
    bool _haveMix = false;
    bool _inFile = false;
    unsigned _fileRate = 0;
    unsigned _fileFrames = 0;
    unsigned _quietFrames = 0;
    std::deque<std::vector<int16_t>> _held;
    unsigned _tick = 0;
    std::string _period;

    // Writer thread
    std::thread _thread;
    std::mutex _mutex;
    std::condition_variable _cond;
    std::deque<Command> _queue;
    unsigned _dropped = 0;
    FILE* _part = nullptr;
    std::string _partPath, _finalPath;
    unsigned _partChannels = 1;

    // Totals (for the status)
    std::atomic<unsigned> _files { 0 };
    std::atomic<uint64_t> _bytes { 0 };
};

    }
}
