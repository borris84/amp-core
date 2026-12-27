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
#include <algorithm>
#include <vector>

#ifdef _WIN32
#include <winsock2.h>
#else
#include <poll.h>
#endif

#include "kc1fsz-tools/Log.h"
#include "kc1fsz-tools/StdPollTimer.h"
#include "kc1fsz-tools/linux/StdClock.h"

#include "amp/TickAligner.h"
#include "Runnable2.h"
#include "EventLoop.h"

namespace kc1fsz {

bool EventLoop::_statsLog = false;

// The clock of the audio tick: it can be made later, to line the tick up with a sound card
class TickClock : public Clock {
public:
    TickClock(Clock& c) : _clock(c) { }
    uint32_t time() const override { return timeUs() / 1000; }
    uint64_t timeUs() const override { return _clock.timeUs() - lateUs; }
    int32_t lateUs = 0;
private:
    Clock& _clock;
};

void EventLoop::run(Log& log, Clock& clock, 
    Runnable** tasks1, unsigned task1Count,
    Runnable2** tasks, unsigned taskCount,
    std::function<bool(Log& log, Clock& clock)> cb, bool trace) {

    TickClock tickClock(clock);
    amp::TickAligner aligner;
    Runnable2* captureTask = nullptr;
    uint64_t lastCaptureUs = 0;
    StdPollTimer timer20ms(tickClock, 20000);
    StdPollTimer timer250ms(clock, 250000);
    StdPollTimer timer1s(clock, 1000000);
    StdPollTimer timer10s(clock, 10000000);

    timer20ms.reset();
    timer250ms.reset();
    timer1s.reset();
    timer10s.reset();

    unsigned long slowestLoopUs = 0;
    unsigned long totalPollUs = 0;
    unsigned long totalWorkUs = 0;
    unsigned long loopCount = 0;   
    unsigned long maxLateUs = 0;

    unsigned long passesOver20Ms = 0;
    uint64_t statsStartUs = clock.timeUs();

    // (one for each task: a program can have any number of them)
    std::vector<unsigned long> usedUs(std::max(taskCount, task1Count) + 1, 0);

    // IMPORTANT POINT: THIS IS THE ACTUAL EVENT LOOP OF THE APPLICATION. THIS
    // WHILE LOOP WILL NEVER EXIT!

    while (true) {        

        uint64_t pollStartUs = clock.timeUs();

        // Gather the FDs that we care about
        const unsigned fdsCapacity = 512;
        unsigned fdsSize = 0;
        pollfd fds[fdsCapacity];

        for (unsigned i = 0; i < taskCount; i++) {
            int used = tasks[i]->getPolls(fds + fdsSize, fdsCapacity - fdsSize);
            if (used < 0) {
                log.error("Not enough poll fds");
                break;
            }
            fdsSize += used;
        }

        // Figure out how long we can sleep without missing the 
        // end of the current 20ms interval. Good audio quality depends
        // on us servicing the 20ms promptly every time.
        uint32_t msLeft = timer20ms.usLeftInInterval();
        msLeft /= 1000;
    
        uint32_t sleepMs = msLeft;
        // But never less than 2ms
        sleepMs = std::max(sleepMs, (uint32_t)2);

        // Block waiting for I/O activity wakeup or sleep timeout
        int rc = 0;
#ifdef _WIN32
        if (fdsSize > 0)
            rc = WSAPoll(fds, fdsSize, sleepMs);
        else 
            // WARNING: It isn't really possible to sleep less than 15-20ms
            // on Windows, so don't expect a very short sleep here.
            Sleep(sleepMs);
#else        
        // For LINUX the entire event loop boils down to this call. The 
        // sleepMs tells the kernel the longest it is allowed to sleep
        // before giving up on the I/O activity and performing an execution
        // cycle.
        //
        // For the Ampersand system we need to be cognizant of the fact that there
        // is a fundamental network audio frame of 20ms, so we never want to sleep
        // for too long in order to provide smooth audio playout or, in the case 
        // of a hub or other radio-less node, smooth audio distribution.
        //
        // On the other hand, be cautious of a program that loops excessively and 
        // consumes high CPU%.
        
        rc = poll(fds, fdsSize, sleepMs);
#endif
        if (rc < 0) {
            log.error("Poll error");
        } 

        uint64_t pollEndUs = clock.timeUs();
        unsigned long pollTimeUs = pollEndUs - pollStartUs;
        totalPollUs += pollTimeUs;

        unsigned long workStartUs = clock.timeUs();

        for (unsigned i = 0; i < task1Count; i++) {
            uint64_t startUs = clock.timeUs();
            tasks1[i]->run();
            uint64_t endUs = clock.timeUs();
            usedUs[i] += (endUs - startUs);
        }

        // A sound card that the tick is lined up with goes first, so that what it has just 
        // captured is in this tick (also when this pass is late)
        if (captureTask) {
            captureTask->run2();
            const uint64_t doneUs = captureTask->getCaptureTimeUs();
            if (doneUs != 0 && doneUs != lastCaptureUs) {
                const bool first = !aligner.isLocked();
                aligner.add(doneUs, captureTask->isAudioIdle());
                tickClock.lateUs = aligner.getPhaseUs();
                if (first && aligner.isLocked())
                    log.info("Audio tick lined up with the sound card (%d us later)", 
                        (int)tickClock.lateUs);
            }
            lastCaptureUs = doneUs;
        }

        // This timer has highest priority since the audio tick rate is time-critical
        uint64_t intervalUs = 0;
        if (timer20ms.poll(&intervalUs)) {
            if (timer20ms.getLateUs() > maxLateUs)
                maxLateUs = timer20ms.getLateUs();
            for (unsigned i = 0; i < taskCount; i++) {
                uint64_t startUs = clock.timeUs();
                tasks[i]->audioRateTick(intervalUs / 1000);
                uint64_t endUs = clock.timeUs();
                usedUs[i] += (endUs - startUs);
            }
        }  

        for (unsigned i = 0; i < taskCount; i++) {
            uint64_t startUs = clock.timeUs();
            if (tasks[i] != captureTask)
                tasks[i]->run2();             
            uint64_t endUs = clock.timeUs();
            usedUs[i] += (endUs - startUs);
            if (!captureTask && tasks[i]->getCaptureTimeUs() != 0)
                captureTask = tasks[i];
        }

        if (timer250ms.poll()) {
            for (unsigned i = 0; i < taskCount; i++)
                tasks[i]->quarterSecTick();
        }

        if (timer1s.poll()) {
            for (unsigned i = 0; i < taskCount; i++)
                tasks[i]->oneSecTick();
        }

        bool showStats = false;

        if (timer10s.poll()) {
            for (unsigned i = 0; i < taskCount; i++)
                tasks[i]->tenSecTick();
            showStats = true;
        }

        if (cb) {
            if (cb(log, clock) == false)
                break;
        }

        unsigned long workEndUs = clock.timeUs();
        unsigned long workTimeUs = workEndUs - workStartUs;
        totalWorkUs += workTimeUs;
        
        if (trace && workTimeUs > 10000)
            log.info("Loop time %lu us", workTimeUs);
        
        if (workTimeUs > 20000)
            passesOver20Ms++;

        if (workTimeUs > slowestLoopUs) {
            slowestLoopUs = workTimeUs;
            if (trace && slowestLoopUs > 5000)
                log.info("Slowest loop %lu us", slowestLoopUs);
        }

        if (_statsLog && showStats) {
            const uint64_t nowUs = clock.timeUs();
            const double spanUs = (double)std::max((uint64_t)1, nowUs - statsStartUs);
            log.info("Loop: %.1f%% busy, passes %.2f ms on average, slowest %.1f ms, %lu over 20 ms, "
                "20 ms tick up to %.1f ms late",
                100.0 * totalWorkUs / spanUs, 
                loopCount ? totalWorkUs / 1000.0 / loopCount : 0.0,
                slowestLoopUs / 1000.0, passesOver20Ms, maxLateUs / 1000.0);
            if (aligner.isLocked())
                log.info("Loop: the tick is %d us later for the sound card, whose blocks come within %d us",
                    (int)aligner.getPhaseUs(), (int)aligner.getSpreadUs());
        }

        if ((trace || _statsLog) && showStats) {
            statsStartUs = clock.timeUs();
            passesOver20Ms = 0;
            // Internal stats
            //log.info("AvgPoll: %6lu, AvgWork: %6lu, MaxWork: %6lu, MaxLate: %6lu", 
            //    totalPollUs / loopCount,
            //    totalWorkUs / loopCount, 
            //    slowestLoopUs,
            //    maxLateUs);

            totalPollUs = 0;
            totalWorkUs = 0;
            maxLateUs = 0;
            slowestLoopUs = 0;
            loopCount = 0;            

            //log.info("Stats:");
            //for (unsigned i = 0; i < taskCount; i++) {
            //    log.info("Task %02u %lu", i, usedUs[i]);
            //}
        }

        loopCount++;
    }
}

}
