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

#include <sys/types.h>

#include <atomic>
#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "CallAudio.h"

namespace kc1fsz {

class Log;

    namespace amp {

class LogFile;

/**
 * Decodes the packet radio (AX.25 at 1200 bit/s, APRS) that callers send, each by itself, so 
 * that a packet isn't spoiled by what somebody else sends at the same time. Direwolf does it: 
 * every caller that transmits gets one of its own, which gets its audio through a pipe, and 
 * ends when the caller has been quiet for a while. They need about 1% of a processor 
 * and 12 MB each. (Linux only)
 *
 * The packets go to a file in Direwolf's own format (CSV), with the caller's node number (or call 
 * sign) as "chan".
 */
class AprsDecoder : public CallAudio {
public:

    struct Config {
        std::string program = "/usr/bin/direwolf";
        // Callers that aren't decoded
        std::set<std::string> ignore;
        // Only these callers (empty: all of them)
        std::set<std::string> only;
        // Told about a packet: the station, and the caller that it came from (in this class's own
        // thread). Not again for a station within againSec.
        std::function<void(const std::string& station, const std::string& node)> heard;
        unsigned againSec = 30;
        // A quiet caller's Direwolf ends after this long
        unsigned idleMs = 60000;
    };

    /** The first line of the file */
    static const char* HEADER;

    AprsDecoder(Log& log, std::shared_ptr<LogFile> file);
    ~AprsDecoder();

    bool start(const Config& cfg, std::string& err);
    void stop();

    virtual void callAudio(const void* call, const char* node, const int16_t* pcm);

    /** 
     * A line of Direwolf's log with the caller in it (public for tests). 
     * @returns Empty if it isn't a packet (ex: the header)
     */
    static std::string logLine(const std::string& line, const std::string& node);

    /** 
     * Takes the next complete line out of what Direwolf has written (public for tests). A comment 
     * that ends with a line end, in quotes, goes over two of its lines: they are put together.
     * @returns False if there is none yet
     */
    static bool nextLine(std::string& text, std::string& line);
    /** 
     * What is said for a packet: $call is the station ("W1AW-9" is "W 1 A W dash 9"), $node the 
     * caller (public for tests). 
     */
    static std::string announcement(const std::string& text, const std::string& station, 
        const std::string& node);

private:

    static constexpr unsigned FRAME = 960;
    using Clock = std::chrono::steady_clock;

    struct Frame {
        const void* call;
        char node[17];
        int16_t pcm[FRAME];
    };
    struct Stream {
        std::string node;
        pid_t pid = 0;
        int in = -1, out = -1;
        // Not written yet, and a line that isn't complete
        std::string audio, text;
        Clock::time_point last, started;
        // There is audio that no silence came after
        bool open = false;
    };

    void _run();
    bool _launch(Stream& s);
    void _write(Stream& s);
    /** @returns False if it has ended */
    bool _read(Stream& s);
    void _finish(Stream& s, bool wait);

    Log& _log;
    std::shared_ptr<LogFile> _file;
    Config _cfg;
    std::string _confPath;
    std::atomic<bool> _running { false };
    std::thread _thread;
    std::mutex _mutex;
    std::vector<Frame> _frames;
    // (only the thread)
    std::map<const void*, Stream> _streams;
    std::map<std::string, Clock::time_point> _told;
    Clock::time_point _notBefore;
    unsigned _failures = 0;
    bool _tooMany = false;
};

    }
}
