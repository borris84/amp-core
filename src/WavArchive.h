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
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace kc1fsz {

class Log;

    namespace amp {

/**
 * Writes audio to WAV files (16-bit mono PCM) in a folder. The audio thread hands
 * the audio over and a thread of our own does the file I/O, so that a slow disk 
 * (an SD card) can't cause a glitch in the audio.
 *
 * Files are named YYYY-MM-DD-HH-MM-SS-<label>.wav in local time, where the time is
 * when the file was opened. If there is already a file of that name then -2, -3 
 * and so on is put on the end of the name.
 */
class WavArchive {
public:

    WavArchive(Log& log);
    ~WavArchive();

    /**
     * Makes the folder if it isn't there and starts the writer.
     * @returns False (with err set) if the folder can't be used.
     */
    bool start(const std::string& dir, std::string& err);

    /** Finishes all the files that are open and stops. */
    void stop();

    /**
     * Starts a file.
     * @param label Goes in the name of the file (anything that isn't a letter, 
     * digit, - or _ is replaced with _).
     * @param sampleRate The sampling rate of the audio that will be written.
     * @returns An id for write() and close().
     */
    uint32_t open(const std::string& label, unsigned sampleRate);

    void write(uint32_t id, const int16_t* pcm, unsigned samples);

    void close(uint32_t id);

    /** The name of a file (without the folder). */
    static std::string fileName(time_t t, const std::string& label);

    static std::string sanitize(const std::string& label);

    const std::string& getDir() const { return _dir; }

private:

    struct Command {
        enum Kind { OPEN, WRITE, CLOSE } kind;
        uint32_t id = 0;
        std::string label;
        time_t time = 0;
        unsigned rate = 0;
        std::vector<int16_t> pcm;
    };

    struct File {
        FILE* f = nullptr;
        unsigned rate = 0;
        uint32_t bytes = 0;
        uint32_t bytesAtLastHeader = 0;
        std::string path;
    };

    void _post(Command&& c);
    void _run();
    void _handle(const Command& c);
    static void _writeHeader(FILE* f, unsigned rate, uint32_t dataBytes);
    void _finish(File& f);

    Log& _log;
    std::string _dir;
    std::thread _thread;
    std::atomic<bool> _running { false };
    std::atomic<uint32_t> _nextId { 1 };
    std::mutex _mutex;
    std::condition_variable _cond;
    std::deque<Command> _queue;
    std::map<uint32_t, File> _files;
};

    }
}
