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
#pragma once

#include <functional>

namespace kc1fsz {

class Log;
class Clock;
class Runnable;
class Runnable2;

class EventLoop {
public:

    /**
     * @param cb (Optional) Called on every cycle. If false is
     * returned then the loop exits.
     */
    static void run(Log& log, Clock& lock, 
        Runnable** tasks1, unsigned task1Count,
        Runnable2** tasks, unsigned taskCount,
        std::function<bool(Log& log, Clock& clock)> cb = nullptr,
        bool trace = false);    

    /**
     * Logs how busy the loop is every 10 seconds: the share of the time it was
     * working (not waiting), its average and slowest pass, how many passes took
     * over 20 ms (the audio frame), and how late the 20 ms tick ran at worst.
     * A loop that is busy most of the time, or whose passes or tick go over 20 ms,
     * can't keep up with the audio.
     */
    static void setStatsLog(bool on) { _statsLog = on; }

private:

    static bool _statsLog;
};

}
